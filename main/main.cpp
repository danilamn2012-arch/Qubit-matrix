#include "display.hpp"
#include "services.hpp"
#include "native_apps.hpp"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <utility>

namespace qubit {
namespace {
constexpr char tag[] = "Qubit";
constexpr int64_t noticeTime = 5000000;
constexpr std::string_view keyboardLayouts[] = {
    "abcdefghijklmnopqrstuvwxyz0123456789.,-?",
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,-?",
    "абвгдеёжзийклмнопрстуфхцчшщъыьэюя.,-?!()",
    "АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ.,-?!()",
    "0123456789-_.:/@+%=&?!,;()[]{}<>#*$^~|'",
    "!\"#$%&'()*+,-./:;<=>?@[\\]^_{}~|\x60"
};
enum class Page { Home, Settings, Wifi, Networks, Api, Display, Chat, ChatMenu, Sources, Source,
                  Keyboard, Store, Offer, Confirm, Native, Versions, Installed };
enum class Edit { Network, Password, Url, Key, Model, Message, Wiki };

std::vector<std::string> chars(std::string_view text) {
    std::vector<std::string> result;
    for (size_t i = 0; i < text.size();) {
        auto start = i;
        readGlyph(text, i);
        result.emplace_back(text.substr(start, i - start));
    }
    return result;
}

class System {
public:
    void start();
    void loop();
private:
    void go(Page page);
    void press(char key, int64_t now);
    void back();
    void openNative(const NativeSpec &spec);
    void redraw();
    void header(std::string_view name, std::string_view right = {});
    void list(std::string_view name, const std::vector<std::string> &items);
    void moveList(char key, int size);
    void detail(std::string_view title, const std::vector<std::string> &lines);
    void tell(const std::string &text);
    void confirm(std::string question, Page parent, std::function<void()> action);
    void edit(Edit target, Page parent, std::string value = {});
    void keyboard(char key);
    void finishEdit();
    void selectNetwork(const Network &network);
    void connect(std::string ssid, std::string pass, bool save);
    void reloadStore();
    void install(const AppOffer &offer);
    void removeApp(const std::string &id, Page parent);
    bool completeRemoval();
    void factoryReset();
    void restart();
    void update(FirmwareRelease release, UpdatePolicy policy, std::string pending = {});
    void sendChat(bool wiki);
    void chatLines();
    std::vector<const NativeSpec *> homeApps() const;
    bool installed(const std::string &id) const;
    bool queue(std::function<Result()> job, std::function<void(Result &&)> done);
    bool setSettings(Settings next);
    void serial();

    Canvas canvas_;
    Display display_;
    Keypad keys_;
    Storage storage_;
    Worker worker_;
    Settings settings_;
    bool healthy_{}, dirty_ = true, netReady_{}, workerReady_{}, previousWifi_{};
    bool busy_{}, haveCatalog_{}, reconnect_ = true, uartReady_{};
    std::atomic<int> progress_{-1};
    int64_t now_{}, noticeUntil_{}, nextReconnect_{};
    Page page_ = Page::Home, parent_ = Page::Home;
    int position_{}, layout_{}, keyX_{}, keyY_{}, offset_{};
    Edit edit_{};
    std::string entry_, status_, prompt_, networkName_, offerId_, draft_, cli_;
    std::vector<Network> networks_;
    std::vector<std::string> chatLines_, detailLines_;
    std::vector<Message> messages_;
    std::vector<Source> sources_;
    Catalog catalog_;
    std::unique_ptr<NativeApp> app_;
    std::unique_ptr<AppContext> appContext_;
    const NativeSpec *activeSpec_{};
    std::function<void(Result &&)> complete_;
    std::function<void()> confirm_;
};

void System::start() {
    now_ = esp_timer_get_time();
    healthy_ = storage_.open();
    settings_ = storage_.loadSettings();
    messages_ = storage_.loadChat();
    chatLines();
    keys_.start();
    display_.start(static_cast<Panel>(settings_.panel), settings_.brightness);
    netReady_ = startWifi();
    workerReady_ = worker_.start();
    uartReady_ = uart_driver_install(UART_NUM_0, 512, 0, 0, nullptr, 0) == ESP_OK;
    redraw();
    const auto *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state{};
    if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        if (healthy_ && workerReady_ && netReady_ && esp_get_free_heap_size() > 35000)
            esp_ota_mark_app_valid_cancel_rollback();
        else esp_ota_mark_app_invalid_rollback_and_reboot();
    }
    if (healthy_ && !settings_.pendingVersion.empty()) {
        auto next = settings_;
        if (next.pendingVersion == firmwareVersion() && findApp(next.pendingApp) &&
            !installed(next.pendingApp) && next.installed.size() < 32)
            next.installed.push_back(next.pendingApp);
        next.pendingVersion.clear();
        next.pendingApp.clear();
        setSettings(std::move(next));
    }
    ESP_LOGI(tag, "QUBIT READY version=%s slot=%s oled=0x%02x storage=%d wifi=%d api_key=%d apps=%u",
        firmwareVersion().c_str(), running->label, display_.address(), healthy_, netReady_,
        !settings_.key.empty(), unsigned(nativeApps().size()));
    if (healthy_) completeRemoval();
    else tell("Ошибка памяти");
}

void System::loop() {
    now_ = esp_timer_get_time();
    if (uartReady_) serial();
    if (char key = keys_.poll(now_)) press(key, now_);
    Result result;
    if (busy_ && worker_.poll(result)) {
        auto callback = std::move(complete_);
        busy_ = false;
        dirty_ = true;
        callback(std::move(result));
    }
    const auto online = wifiConnected();
    if (online != previousWifi_) { previousWifi_ = online; dirty_ = true; }
    if (!online && reconnect_ && !busy_ && netReady_ && !settings_.ssid.empty() && now_ >= nextReconnect_)
        connect(settings_.ssid, settings_.password, false);
    if (app_ && app_->onTick(now_, *appContext_)) dirty_ = true;
    if (noticeUntil_ && now_ >= noticeUntil_) {
        noticeUntil_ = 0;
        dirty_ = true;
    }
    static int shown = -1;
    const auto percent = progress_.load();
    if (percent != shown) { shown = percent; dirty_ = true; }
    if (dirty_) redraw();
    vTaskDelay(pdMS_TO_TICKS(10));
}

bool System::setSettings(Settings next) {
    if (!storage_.saveSettings(next)) {
        tell("Ошибка сохранения");
        return false;
    }
    settings_ = std::move(next);
    dirty_ = true;
    return true;
}
bool System::queue(std::function<Result()> job, std::function<void(Result &&)> done) {
    if (busy_) { tell("Подождите"); return false; }
    if (!workerReady_ || !worker_.submit(std::move(job))) { tell("Служба недоступна"); return false; }
    complete_ = std::move(done);
    busy_ = true;
    dirty_ = true;
    return true;
}
void System::go(Page page) {
    if (page_ == Page::Native && app_) {
        app_->onClose(*appContext_);
        app_.reset();
        appContext_.reset();
    }
    page_ = page;
    position_ = 0;
    offset_ = 0;
    dirty_ = true;
}
void System::tell(const std::string &text) {
    status_ = text;
    noticeUntil_ = now_ + noticeTime;
    dirty_ = true;
}
bool System::installed(const std::string &id) const {
    return std::find(settings_.installed.begin(), settings_.installed.end(), id) != settings_.installed.end();
}
std::vector<const NativeSpec *> System::homeApps() const {
    std::vector<const NativeSpec *> result;
    for (const auto &spec : nativeApps())
        if (installed(spec.id)) result.push_back(&spec);
    return result;
}
void System::openNative(const NativeSpec &spec) {
    go(Page::Native);
    activeSpec_ = &spec;
    app_ = spec.create();
    appContext_ = std::make_unique<AppContext>(storage_, spec.id);
    app_->onOpen(*appContext_);
}

void System::header(std::string_view name, std::string_view right) {
    canvas_.text(3, 2, name, right.empty() ? 17 : 15);
    if (!right.empty()) {
        int count = std::min(int(glyphCount(right)), 6);
        canvas_.text(126 - count * 6, 2, right, count);
    } else {
        if (wifiConnected()) {
            canvas_.box(117, 7, 2, 2);
            canvas_.box(121, 5, 2, 4);
            canvas_.box(125, 3, 2, 6);
        } else {
            canvas_.pixel(121, 4);
            canvas_.pixel(123, 6);
            canvas_.pixel(125, 8);
        }
    }
    canvas_.box(0, 11, 128, 1);
}
void System::list(std::string_view name, const std::vector<std::string> &items) {
    std::string info;
    if (progress_.load() >= 0) info = std::to_string(progress_.load()) + "%";
    else if (busy_) info = "...";
    header(name, info);
    const int first = std::max(0, position_ - 2);
    for (int row = 0; row < 3 && first + row < int(items.size()); ++row) {
        const int index = first + row, y = 14 + 16 * row;
        bool selected = index == position_;
        canvas_.roundBox(2, y, 122, 15, selected);
        canvas_.text(7, y + 4, items[index], 19, !selected);
    }
    if (items.size() > 3) {
        int y = 15 + position_ * 44 / (items.size() - 1);
        canvas_.box(126, y, 1, 4);
    }
}
void System::detail(std::string_view title, const std::vector<std::string> &lines) {
    header(title, busy_ ? "..." : "");
    for (int i = 0; i < 6 && offset_ + i < int(lines.size()); ++i)
        canvas_.text(2, 14 + i * 8, lines[offset_ + i], 20);
}
void System::redraw() {
    dirty_ = false;
    canvas_.clear();
    switch (page_) {
    case Page::Home: {
        std::vector<std::string> titles{"Настройки", "ИИ", "Магазин"};
        for (auto *app : homeApps()) titles.emplace_back(app->name);
        list("Qubit Matrix", titles);
        break;
    }
    case Page::Settings:
        list("Настройки", {"Wi-Fi", "Модель и API", "Дисплей", "Версия " + firmwareVersion(), "Заводской сброс"});
        break;
    case Page::Wifi: list("Wi-Fi", {"Найти сети", "Ввести имя сети", "Переподключиться",
                                    settings_.ssid.empty() ? "Сеть не выбрана" : settings_.ssid}); break;
    case Page::Networks: {
        std::vector<std::string> names;
        for (const auto &entry : networks_) names.push_back((entry.locked ? "* " : "  ") + entry.ssid);
        if (names.empty()) names.push_back(busy_ ? "Поиск..." : "Сетей нет");
        list("Сети Wi-Fi", names);
        break;
    }
    case Page::Api: list("Модель и API", {"URL", settings_.key.empty() ? "Ввести API-ключ" : "Изменить API-ключ",
                                           "Модель", "Заводские параметры"}); break;
    case Page::Display: {
        const char *names[] = {"SH1107", "SSD1306", "SH1106", "SH1107 180"};
        list("Дисплей", {std::string("Профиль ") + names[settings_.panel],
                          "Яркость " + std::to_string(settings_.brightness) + "%"});
        break;
    }
    case Page::Chat: detail("ИИ", chatLines_); break;
    case Page::ChatMenu: list("Действия чата", {"Написать", "Поиск в Википедии", "Источники", "Новый чат"}); break;
    case Page::Sources: {
        std::vector<std::string> names;
        for (const auto &source : sources_) names.push_back(source.title);
        list("Источники", names);
        break;
    }
    case Page::Source: detail("Ссылка", detailLines_); break;
    case Page::Keyboard: {
        static constexpr std::string_view labels[] = {"abc", "ABC", "абв", "АБВ", "123", "sym"};
        static constexpr std::string_view titles[] = {"Имя сети", "Пароль Wi-Fi", "URL", "API-ключ",
                                                      "Модель", "Сообщение", "Поиск"};
        canvas_.text(2, 0, titles[int(edit_)], 15);
        canvas_.text(101, 0, labels[layout_], 4);
        const bool mask = edit_ == Edit::Key || edit_ == Edit::Password;
        const auto value = mask ? std::string(std::min<size_t>(20, glyphCount(entry_)), '*') : tail(entry_, 20);
        canvas_.text(2, 9, value, 20);
        canvas_.pixel(2 + 6 * std::min<int>(20, glyphCount(value)), 15);
        const auto letters = chars(keyboardLayouts[layout_]);
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 10; ++col) {
                size_t index = row * 10 + col;
                const int x = 4 + col * 12, y = 19 + row * 11;
                const bool active = row == keyY_ && col == keyX_;
                canvas_.roundBox(x, y, 11, 10, active);
                if (index < letters.size()) canvas_.text(x + 3, y + 1, letters[index], 1, !active);
            }
        break;
    }
    case Page::Store: {
        std::vector<std::string> names;
        if (haveCatalog_) {
            names.emplace_back("Версии системы");
            for (const auto &app : catalog_.apps) names.push_back((installed(app.id) ? "+ " : "") + app.name);
        } else names.push_back(busy_ ? "Загрузка..." : "Загрузить каталог");
        names.emplace_back("Установленные");
        list("Магазин", names);
        break;
    }
    case Page::Versions: {
        const auto running = firmwareVersion();
        std::vector<std::string> versions;
        auto add = [&](const FirmwareRelease &release) {
            versions.push_back(release.version + (release.version == running ? " (текущая)" : ""));
        };
        add(catalog_.latest);
        for (const auto &release : catalog_.history) add(release);
        list("Версии системы", versions);
        break;
    }
    case Page::Installed: {
        std::vector<std::string> names;
        for (const auto &id : settings_.installed) {
            const auto *app = findApp(id);
            names.push_back(app ? app->name : id);
        }
        if (names.empty()) names.emplace_back("Список пуст");
        list("Установленные", names);
        break;
    }
    case Page::Offer: {
        const auto match = std::find_if(catalog_.apps.begin(), catalog_.apps.end(),
            [&](const AppOffer &app) { return app.id == offerId_; });
        if (match == catalog_.apps.end()) break;
        header(match->name);
        auto lines = wrap(match->summary, 20);
        for (size_t i = 0; i < std::min<size_t>(3, lines.size()); ++i)
            canvas_.text(3, 15 + i * 8, lines[i], 20);
        canvas_.roundBox(2, 45, 122, 16, true);
        canvas_.center(2, 49, 122, installed(offerId_) ? "Удалить" : "Установить", false);
        break;
    }
    case Page::Confirm: {
        header("Подтверждение");
        auto lines = wrap(prompt_, 20);
        for (size_t i = 0; i < std::min<size_t>(3, lines.size()); ++i) canvas_.text(3, 15 + i * 9, lines[i], 20);
        canvas_.roundBox(2, 45, 60, 16, position_ == 0);
        canvas_.roundBox(66, 45, 60, 16, position_ == 1);
        canvas_.center(2, 49, 60, "Отмена", position_ != 0);
        canvas_.center(66, 49, 60, "Да", position_ != 1);
        break;
    }
    case Page::Native:
        if (app_) { header(activeSpec_->name); app_->draw(canvas_); }
        break;
    }
    if (noticeUntil_) {
        auto lines = wrap(status_, 20);
        const int rows = std::min<int>(2, lines.size());
        const int h = 4 + rows * 8;
        canvas_.box(0, 64 - h, 128, h, false);
        canvas_.roundBox(1, 64 - h, 126, h, true);
        for (int i = 0; i < rows; ++i) canvas_.center(2, 66 - h + i * 8, 124, lines[i], false);
    }
    display_.draw(canvas_);
}

void System::moveList(char key, int size) {
    if (!size) return;
    if (key == '2' || key == '4') position_ = (position_ + size - 1) % size;
    if (key == '8' || key == '6') position_ = (position_ + 1) % size;
}
void System::confirm(std::string question, Page parent, std::function<void()> action) {
    go(Page::Confirm);
    prompt_ = std::move(question);
    parent_ = parent;
    confirm_ = std::move(action);
}
void System::back() {
    switch (page_) {
    case Page::Home: break;
    case Page::Wifi: case Page::Api: case Page::Display: go(Page::Settings); break;
    case Page::Networks: go(Page::Wifi); break;
    case Page::ChatMenu: go(Page::Chat); offset_ = std::max(0, int(chatLines_.size()) - 6); break;
    case Page::Sources: go(Page::ChatMenu); break;
    case Page::Source: go(Page::Sources); break;
    case Page::Confirm: go(parent_); confirm_ = {}; break;
    case Page::Offer: case Page::Versions: case Page::Installed: go(Page::Store); break;
    case Page::Keyboard:
        if (edit_ == Edit::Message || edit_ == Edit::Wiki) draft_ = entry_;
        go(parent_);
        if (page_ == Page::Chat) offset_ = std::max(0, int(chatLines_.size()) - 6);
        break;
    default: go(Page::Home); break;
    }
}
void System::press(char key, int64_t now) {
    noticeUntil_ = 0;
    dirty_ = true;
    if (key == 'B') {
        if (page_ == Page::Keyboard && (edit_ == Edit::Message || edit_ == Edit::Wiki)) draft_ = entry_;
        if (page_ == Page::Confirm) confirm_ = {};
        go(Page::Home);
        return;
    }
    if (key == 'A') { back(); return; }
    switch (page_) {
    case Page::Home: {
        auto built = homeApps();
        moveList(key, 3 + built.size());
        if (key != '5') break;
        if (position_ == 0) go(Page::Settings);
        else if (position_ == 1) { go(Page::Chat); offset_ = std::max(0, int(chatLines_.size()) - 6); }
        else if (position_ == 2) { go(Page::Store); if (!haveCatalog_) reloadStore(); }
        else openNative(*built[position_ - 3]);
        break;
    }
    case Page::Settings:
        moveList(key, 5);
        if (key == '5') {
            if (position_ == 0) go(Page::Wifi);
            else if (position_ == 1) go(Page::Api);
            else if (position_ == 2) go(Page::Display);
            else if (position_ == 3) { go(Page::Store); reloadStore(); }
            else confirm("Стереть Wi-Fi, историю и данные приложений?", Page::Settings, [this] { factoryReset(); });
        }
        break;
    case Page::Wifi:
        moveList(key, 4);
        if (key != '5') break;
        if (position_ == 0) {
            if (queue(findNetworks, [this](Result &&result) {
                networks_ = std::move(result.networks);
                if (!result.error.empty()) tell(result.error);
            })) { networks_.clear(); go(Page::Networks); }
        } else if (position_ == 1) edit(Edit::Network, Page::Wifi);
        else if (position_ == 2 && !settings_.ssid.empty()) connect(settings_.ssid, settings_.password, false);
        else if (position_ == 3 && !settings_.ssid.empty()) tell(settings_.ssid);
        break;
    case Page::Networks:
        moveList(key, networks_.size());
        if (key == '5' && !networks_.empty()) selectNetwork(networks_[position_]);
        break;
    case Page::Api:
        moveList(key, 4);
        if (key != '5') break;
        if (position_ == 0) edit(Edit::Url, Page::Api, settings_.url);
        else if (position_ == 1) edit(Edit::Key, Page::Api);
        else if (position_ == 2) edit(Edit::Model, Page::Api, settings_.model);
        else confirm("Восстановить URL, ключ и модель?", Page::Api, [this] {
            auto next = settings_;
            next.url = defaultUrl;
            next.model = defaultModel;
            next.key = storage_.defaultKey();
            setSettings(std::move(next));
        });
        break;
    case Page::Display:
        if (key == '2' || key == '8') moveList(key, 2);
        else if (key == '5' || key == '4' || key == '6') {
            auto next = settings_;
            const bool forward = key != '4';
            if (position_ == 0) next.panel = (next.panel + (forward ? 1 : 3)) % 4;
            else next.brightness = std::clamp(next.brightness + (forward ? 10 : -10), 0, 100);
            if (setSettings(std::move(next))) display_.start(static_cast<Panel>(settings_.panel), settings_.brightness);
        }
        break;
    case Page::Chat:
        if (key == '2') offset_ = std::max(0, offset_ - 1);
        if (key == '8') offset_ = std::min(std::max(0, int(chatLines_.size()) - 6), offset_ + 1);
        if (key == '4') offset_ = std::max(0, offset_ - 6);
        if (key == '6') offset_ = std::min(std::max(0, int(chatLines_.size()) - 6), offset_ + 6);
        if (key == 'D') edit(Edit::Message, Page::Chat, draft_);
        if (key == '5') go(Page::ChatMenu);
        break;
    case Page::ChatMenu:
        moveList(key, 4);
        if (key != '5') break;
        if (position_ == 0) edit(Edit::Message, Page::Chat, draft_);
        else if (position_ == 1) edit(Edit::Wiki, Page::Chat, draft_);
        else if (position_ == 2) {
            sources_.clear();
            for (auto it = messages_.rbegin(); it != messages_.rend(); ++it)
                if (!it->sources.empty()) { sources_ = it->sources; break; }
            if (sources_.empty()) tell("Источников пока нет");
            else go(Page::Sources);
        } else if (!busy_) confirm("Очистить текущий чат?", Page::Chat, [this] {
            if (storage_.saveChat({})) { messages_.clear(); draft_.clear(); chatLines(); }
            else tell("Ошибка сохранения");
        });
        else tell("Дождитесь ответа");
        break;
    case Page::Sources:
        moveList(key, sources_.size());
        if (key == '5' && !sources_.empty()) {
            const auto &source = sources_[position_];
            detailLines_ = wrap(source.title + "\n\n" + source.url, 20);
            go(Page::Source);
        }
        break;
    case Page::Source:
        if (key == '2' || key == '4') offset_ = std::max(0, offset_ - 1);
        if (key == '8' || key == '6') offset_ = std::min(std::max(0, int(detailLines_.size()) - 6), offset_ + 1);
        break;
    case Page::Keyboard: keyboard(key); break;
    case Page::Store: {
        if (key == 'D') { reloadStore(); break; }
        const int installedRow = 1 + (haveCatalog_ ? static_cast<int>(catalog_.apps.size()) : 0);
        moveList(key, installedRow + 1);
        if (key != '5') break;
        if (position_ == installedRow) { completeRemoval(); go(Page::Installed); }
        else if (!haveCatalog_) reloadStore();
        else if (position_ == 0) go(Page::Versions);
        else { offerId_ = catalog_.apps[position_ - 1].id; go(Page::Offer); }
        break;
    }
    case Page::Versions: {
        moveList(key, 1 + catalog_.history.size());
        if (key != '5') break;
        auto release = position_ == 0 ? catalog_.latest : catalog_.history[position_ - 1];
        const auto running = firmwareVersion();
        if (release.version == running) { tell("Версия установлена"); break; }
        const bool newer = newerVersion(release.version, running);
        auto question = (newer ? "Обновить до " : "Вернуть версию ") + release.version + "?";
        confirm(std::move(question), Page::Versions, [this, release = std::move(release), newer] {
            update(release, newer ? UpdatePolicy::UpgradeOnly : UpdatePolicy::AllowOlder);
        });
        break;
    }
    case Page::Installed:
        moveList(key, settings_.installed.size());
        if (key == '5' && !settings_.installed.empty())
            removeApp(settings_.installed[position_], Page::Installed);
        break;
    case Page::Offer:
        if (key == '5') {
            auto found = std::find_if(catalog_.apps.begin(), catalog_.apps.end(),
                [&](const AppOffer &app) { return app.id == offerId_; });
            if (found != catalog_.apps.end()) install(*found);
        }
        break;
    case Page::Confirm:
        moveList(key, 2);
        if (key == '5') {
            auto action = std::move(confirm_);
            bool yes = position_ == 1;
            go(parent_);
            if (yes && action) action();
        }
        break;
    case Page::Native:
        if (app_) app_->onKey(key, now, *appContext_);
        break;
    }
}

void System::edit(Edit target, Page parent, std::string value) {
    go(Page::Keyboard);
    edit_ = target;
    parent_ = parent;
    entry_ = std::move(value);
    keyX_ = keyY_ = 0;
    layout_ = target == Edit::Message || target == Edit::Wiki ? 2 : 0;
}
void System::keyboard(char key) {
    if (key == '2') keyY_ = (keyY_ + 3) % 4;
    if (key == '8') keyY_ = (keyY_ + 1) % 4;
    if (key == '4') keyX_ = (keyX_ + 9) % 10;
    if (key == '6') keyX_ = (keyX_ + 1) % 10;
    if (key == 'C') layout_ = (layout_ + 1) % 6;
    if (key == '*') deleteGlyph(entry_);
    if (key == 'D') finishEdit();
    if (key != '5' && key != '#') return;
    const auto letters = chars(keyboardLayouts[layout_]);
    const size_t index = keyY_ * 10 + keyX_;
    const std::string value = key == '#' ? " " : index < letters.size() ? letters[index] : "";
    const size_t limits[] = {32, 64, 200, 240, 160, 1100, 350};
    if (entry_.size() + value.size() > limits[int(edit_)]) tell("Поле заполнено");
    else entry_ += value;
}
void System::finishEdit() {
    if (edit_ == Edit::Message || edit_ == Edit::Wiki) {
        if (entry_.find_first_not_of(' ') == std::string::npos) { tell("Введите текст"); return; }
        if (busy_) { tell("Подождите"); return; }
        draft_ = entry_;
        const bool wiki = edit_ == Edit::Wiki;
        go(Page::Chat);
        offset_ = std::max(0, int(chatLines_.size()) - 6);
        sendChat(wiki);
        return;
    }
    if (edit_ == Edit::Network) {
        if (entry_.empty()) { tell("Введите имя сети"); return; }
        networkName_ = entry_;
        edit(Edit::Password, Page::Wifi);
        return;
    }
    if (edit_ == Edit::Password) {
        if (busy_) { tell("Подождите"); return; }
        if (!entry_.empty() && entry_.size() < 8) { tell("Пароль от 8 байт"); return; }
        auto password = std::move(entry_);
        go(Page::Wifi);
        connect(networkName_, std::move(password), true);
        return;
    }
    auto next = settings_;
    switch (edit_) {
    case Edit::Url:
        if (!validProvider(entry_)) { tell("Введите HTTPS URL"); return; }
        if (origin(entry_) != origin(settings_.url)) next.key.clear();
        next.url = entry_;
        break;
    case Edit::Key: next.key = entry_; break;
    case Edit::Model:
        if (entry_.find_first_not_of(' ') == std::string::npos) { tell("Введите модель"); return; }
        next.model = entry_;
        break;
    default: return;
    }
    const bool newKey = edit_ == Edit::Url && next.key.empty();
    if (setSettings(std::move(next))) {
        go(Page::Api);
        if (newKey) edit(Edit::Key, Page::Api);
    }
}
void System::selectNetwork(const Network &network) {
    if (network.locked) {
        networkName_ = network.ssid;
        edit(Edit::Password, Page::Networks);
    } else {
        const auto ssid = network.ssid;
        go(Page::Wifi);
        connect(ssid, {}, true);
    }
}
void System::connect(std::string ssid, std::string pass, bool save) {
    nextReconnect_ = now_ + 35000000;
    auto run = [ssid, pass] { return connectWifi(ssid, pass); };
    auto done = [this, ssid = std::move(ssid), pass = std::move(pass), save](Result &&result) {
        if (!result.error.empty()) { if (save || page_ == Page::Wifi) tell(result.error); return; }
        if (save) {
            auto next = settings_;
            next.ssid = ssid;
            next.password = pass;
            if (setSettings(std::move(next))) tell("Wi-Fi подключён");
            else reconnect_ = false;
        } else if (page_ == Page::Wifi) tell("Wi-Fi подключён");
    };
    queue(std::move(run), std::move(done));
}
void System::reloadStore() {
    queue(readCatalog, [this](Result &&result) {
        if (!result.error.empty()) { tell(result.error); return; }
        catalog_ = std::move(result.catalog);
        haveCatalog_ = true;
        if (page_ == Page::Store) position_ = 0;
    });
}
void System::install(const AppOffer &offer) {
    if (installed(offer.id)) { removeApp(offer.id, Page::Offer); return; }
    if (!completeRemoval()) return;
    if (settings_.installed.size() >= 32) tell("Меню заполнено");
    else if (findApp(offer.id)) {
        auto next = settings_;
        next.installed.push_back(offer.id);
        if (setSettings(std::move(next))) { go(Page::Store); tell("Установлено"); }
    } else if (newerVersion(catalog_.latest.version, firmwareVersion())) {
        confirm("Установить с обновлением?", Page::Offer, [this, selected = offer.id, release = catalog_.latest] {
            update(release, UpdatePolicy::UpgradeOnly, selected);
        });
    } else tell("Нет сборки приложения");
}
bool System::completeRemoval() {
    if (settings_.pendingRemoval.empty()) return true;
    if (!storage_.eraseAppData(settings_.pendingRemoval)) {
        tell("Ошибка удаления данных");
        return false;
    }
    auto next = settings_;
    next.pendingRemoval.clear();
    return setSettings(std::move(next));
}
void System::removeApp(const std::string &id, Page parent) {
    confirm("Удалить приложение и его данные?", parent, [this, selected = id] {
        if (busy_) { tell("Подождите"); return; }
        if (!completeRemoval()) return;
        auto next = settings_;
        std::erase(next.installed, selected);
        next.pendingRemoval = selected;
        if (setSettings(std::move(next)) && completeRemoval()) tell("Удалено");
    });
}
void System::factoryReset() {
    if (busy_) { tell("Подождите"); return; }
    if (!healthy_ || !storage_.requestFactoryReset(settings_.panel)) {
        tell("Ошибка сброса");
        return;
    }
    restart();
}
void System::restart() {
    tell("Перезапуск");
    redraw();
    vTaskDelay(pdMS_TO_TICKS(350));
    esp_restart();
}
void System::update(FirmwareRelease release, UpdatePolicy policy, std::string pending) {
    if (busy_) { tell("Подождите"); return; }
    if (!wifiConnected()) { tell("Подключите Wi-Fi"); return; }
    if (!completeRemoval()) return;
    auto next = settings_;
    next.pendingApp = std::move(pending);
    next.pendingVersion = release.version;
    if (!setSettings(std::move(next))) return;
    auto clean = [this] {
        auto copy = settings_;
        copy.pendingApp.clear();
        copy.pendingVersion.clear();
        setSettings(std::move(copy));
    };
    if (!queue([this, release = std::move(release), policy] {
        return downloadUpdate(release, policy, [this](int percent) { progress_.store(percent); });
    }, [this, clean](Result &&result) {
        progress_.store(-1);
        if (!result.error.empty()) { clean(); tell(result.error); return; }
        ESP_LOGI(tag, "QUBIT OTA OK version=%s", settings_.pendingVersion.c_str());
        restart();
    })) clean();
    else {
        go(Page::Store);
        progress_.store(0);
    }
}
void System::chatLines() {
    chatLines_.clear();
    for (const auto &message : messages_) {
        auto lines = wrap(std::string(message.user ? "Вы: " : "ИИ: ") + message.text, 20);
        chatLines_.insert(chatLines_.end(), lines.begin(), lines.end());
        if (!message.sources.empty()) chatLines_.push_back("Источники: " + std::to_string(message.sources.size()));
        chatLines_.push_back("");
    }
    if (!chatLines_.empty()) chatLines_.pop_back();
    else chatLines_.push_back("5  Написать");
}
void System::sendChat(bool wiki) {
    const auto sent = draft_;
    auto conversation = messages_;
    conversation.push_back({true, sent, {}});
    auto run = [provider = settings_, conversation, wiki] { return askModel(provider, conversation, wiki); };
    auto done = [this, sent](Result &&result) {
        if (!result.error.empty()) {
            chatLines();
            if (page_ == Page::Chat) offset_ = std::max(0, int(chatLines_.size()) - 6);
            tell(result.error);
            return;
        }
        messages_.push_back({true, sent, {}});
        messages_.push_back(std::move(result.answer));
        if (messages_.size() > 8) messages_.erase(messages_.begin(), messages_.begin() + 2);
        if (!storage_.saveChat(messages_)) tell("История не сохранена");
        if (draft_ == sent) draft_.clear();
        chatLines();
        if (page_ == Page::Chat) offset_ = std::max(0, int(chatLines_.size()) - 6);
    };
    if (queue(std::move(run), std::move(done))) {
        chatLines();
        for (auto &line : wrap("Вы: " + sent, 20)) chatLines_.push_back(std::move(line));
        if (page_ == Page::Chat) offset_ = std::max(0, int(chatLines_.size()) - 6);
    }
}

void System::serial() {
    uint8_t input[32];
    const int got = uart_read_bytes(UART_NUM_0, input, sizeof input, 0);
    for (int i = 0; i < got; ++i) {
        const char ch = static_cast<char>(input[i]);
        if (ch == '\r' || ch == '\n') {
            if (cli_ == "STATUS") {
                printf("QUBIT STATUS version=%s oled=0x%02x wifi=%d api_key=%d apps=%u networks=%u page=%d\n",
                    firmwareVersion().c_str(), display_.address(), wifiConnected(), !settings_.key.empty(),
                    unsigned(nativeApps().size()), unsigned(networks_.size()), int(page_));
            } else if (cli_ == "FRAME") {
                printf("QUBIT FRAME ");
                for (auto byte : canvas_.pixels()) printf("%02x", byte);
                printf("\n");
            } else if (cli_.size() == 5 && cli_.starts_with("KEY ") && strchr("1234567890ABCD*#", cli_[4])) {
                press(cli_[4], now_);
                printf("QUBIT KEY OK\n");
            } else if (cli_.size() == 9 && cli_.starts_with("DISPLAY ") && cli_[8] >= '0' && cli_[8] <= '3') {
                auto next = settings_;
                next.panel = cli_[8] - '0';
                if (setSettings(std::move(next))) {
                    display_.start(static_cast<Panel>(settings_.panel), settings_.brightness);
                    printf("QUBIT OLED 0x%02x\n", display_.address());
                }
            }
            cli_.clear();
        } else if (ch >= ' ' && ch <= '~' && cli_.size() < 40) cli_ += ch;
    }
}
} // namespace
} // namespace qubit

extern "C" void app_main() {
    static qubit::System system;
    system.start();
    for (;;) system.loop();
}
