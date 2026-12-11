#include "services.hpp"
#include "json.hpp"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

namespace qubit {
namespace {
constexpr char storagePartition[] = "qsettings";
constexpr size_t maxChatBytes = 96000;
constexpr EventBits_t gotIp = 1, failed = 2;
EventGroupHandle_t wifiState{};

std::string readString(nvs_handle_t handle, const char *name, size_t max) {
    size_t size = 0;
    if (!handle || nvs_get_str(handle, name, nullptr, &size) != ESP_OK || size < 1 || size > max + 1) return {};
    std::string value(size, '\0');
    if (nvs_get_str(handle, name, value.data(), &size) != ESP_OK) return {};
    value.resize(size - 1);
    return value;
}
bool writeString(nvs_handle_t handle, const char *name, const std::string &value) {
    return handle && nvs_set_str(handle, name, value.c_str()) == ESP_OK && nvs_commit(handle) == ESP_OK;
}
bool eraseKey(nvs_handle_t handle, const char *name) {
    if (!handle) return false;
    const auto erased = nvs_erase_key(handle, name);
    return erased == ESP_ERR_NVS_NOT_FOUND || (erased == ESP_OK && nvs_commit(handle) == ESP_OK);
}
bool eraseNamespace(nvs_handle_t handle) {
    return handle && nvs_erase_all(handle) == ESP_OK && nvs_commit(handle) == ESP_OK;
}
void wifiEvent(void *, esp_event_base_t base, int32_t id, void *) {
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(wifiState, gotIp);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(wifiState, gotIp);
        xEventGroupSetBits(wifiState, failed);
    }
}
} // namespace

bool Storage::open() {
    if (nvs_flash_init_partition(storagePartition) != ESP_OK) return false;
    if (nvs_open_from_partition(storagePartition, "config", NVS_READWRITE, &config_) != ESP_OK ||
        nvs_open_from_partition(storagePartition, "defaults", NVS_READWRITE, &defaults_) != ESP_OK ||
        nvs_open_from_partition(storagePartition, "apps", NVS_READWRITE, &apps_) != ESP_OK ||
        nvs_open_from_partition(storagePartition, "maintenance", NVS_READWRITE, &maintenance_) != ESP_OK)
        return false;
    return finishFactoryReset();
}
bool Storage::requestFactoryReset(int panel) {
    if (!maintenance_ || !defaults_) return false;
    return nvs_set_i32(defaults_, "oled_panel", std::clamp(panel, 0, 3)) == ESP_OK &&
           nvs_commit(defaults_) == ESP_OK &&
           nvs_set_u8(maintenance_, "factory_reset", 1) == ESP_OK &&
           nvs_commit(maintenance_) == ESP_OK;
}
bool Storage::finishFactoryReset() {
    uint8_t requested = 0;
    const auto read = nvs_get_u8(maintenance_, "factory_reset", &requested);
    if (read == ESP_ERR_NVS_NOT_FOUND) return true;
    if (read != ESP_OK) return false;
    if (requested != 1) return eraseKey(maintenance_, "factory_reset");
    return eraseNamespace(config_) && eraseNamespace(apps_) && eraseKey(maintenance_, "factory_reset");
}

std::string Storage::defaultKey() {
    return readString(defaults_, "router_key", 240);
}
Settings Storage::loadSettings() {
    Settings settings;
    int32_t factoryPanel = 0;
    if (defaults_ && nvs_get_i32(defaults_, "oled_panel", &factoryPanel) == ESP_OK)
        settings.panel = std::clamp(static_cast<int>(factoryPanel), 0, 3);
    auto value = readString(config_, "settings", 8192);
    auto doc = parse(value);
    if (!cJSON_IsObject(doc.get())) {
        settings.key = defaultKey();
        return settings;
    }
    settings.ssid = field(doc.get(), "ssid");
    settings.password = field(doc.get(), "password");
    settings.url = field(doc.get(), "url");
    settings.key = field(doc.get(), "key");
    settings.model = field(doc.get(), "model");
    if (!validProvider(settings.url)) { settings.url = defaultUrl; settings.key = defaultKey(); }
    if (settings.model.empty()) settings.model = defaultModel;
    settings.panel = std::clamp(number(doc.get(), "panel", settings.panel), 0, 3);
    settings.brightness = std::clamp(number(doc.get(), "brightness", 65), 0, 100);
    auto *apps = get(doc.get(), "installed");
    const cJSON *item = nullptr;
    if (cJSON_IsArray(apps)) cJSON_ArrayForEach(item, apps) {
        auto id = stringOf(item);
        if (validId(id) && settings.installed.size() < 32) settings.installed.push_back(std::move(id));
    }
    settings.pendingApp = field(doc.get(), "pendingApp");
    settings.pendingVersion = field(doc.get(), "pendingVersion");
    settings.pendingRemoval = field(doc.get(), "pendingRemoval");
    if (!validId(settings.pendingRemoval)) settings.pendingRemoval.clear();
    return settings;
}
bool Storage::saveSettings(const Settings &settings) {
    auto doc = object();
    put(doc.get(), "ssid", settings.ssid);
    put(doc.get(), "password", settings.password);
    put(doc.get(), "url", settings.url);
    put(doc.get(), "key", settings.key);
    put(doc.get(), "model", settings.model);
    cJSON_AddNumberToObject(doc.get(), "panel", settings.panel);
    cJSON_AddNumberToObject(doc.get(), "brightness", settings.brightness);
    auto *apps = cJSON_AddArrayToObject(doc.get(), "installed");
    for (const auto &id : settings.installed) cJSON_AddItemToArray(apps, cJSON_CreateString(id.c_str()));
    put(doc.get(), "pendingApp", settings.pendingApp);
    put(doc.get(), "pendingVersion", settings.pendingVersion);
    put(doc.get(), "pendingRemoval", settings.pendingRemoval);
    auto encoded = stringify(doc.get());
    return !encoded.empty() && writeString(config_, "settings", encoded);
}
bool Storage::saveChat(const std::vector<Message> &messages) {
    auto doc = array();
    for (const auto &message : messages) {
        auto *item = cJSON_CreateObject();
        cJSON_AddItemToArray(doc.get(), item);
        cJSON_AddBoolToObject(item, "user", message.user);
        put(item, "text", message.text);
        if (!message.sources.empty()) {
            auto *refs = cJSON_AddArrayToObject(item, "refs");
            for (const auto &source : message.sources) {
                auto *ref = cJSON_CreateObject();
                cJSON_AddItemToArray(refs, ref);
                put(ref, "title", source.title);
                put(ref, "url", source.url);
            }
        }
    }
    auto encoded = stringify(doc.get());
    if (!config_ || encoded.empty() || encoded.size() > maxChatBytes) return false;
    return nvs_set_blob(config_, "chat", encoded.data(), encoded.size()) == ESP_OK && nvs_commit(config_) == ESP_OK;
}
std::vector<Message> Storage::loadChat() {
    size_t size = 0;
    if (!config_ || nvs_get_blob(config_, "chat", nullptr, &size) != ESP_OK || size > maxChatBytes) return {};
    std::string value(size, '\0');
    if (nvs_get_blob(config_, "chat", value.data(), &size) != ESP_OK) return {};
    auto doc = parse(value);
    if (!cJSON_IsArray(doc.get())) return {};
    std::vector<Message> result;
    const cJSON *item = nullptr;
    cJSON_ArrayForEach(item, doc.get()) {
        auto value = field(item, "text");
        if (value.empty() || result.size() >= 8) continue;
        Message message{cJSON_IsTrue(get(item, "user")) != 0, std::move(value), {}};
        auto *refs = get(item, "refs");
        const cJSON *ref = nullptr;
        if (cJSON_IsArray(refs)) cJSON_ArrayForEach(ref, refs) {
            if (message.sources.size() == 6) break;
            message.sources.push_back({field(ref, "title"), field(ref, "url"), {}});
        }
        result.push_back(std::move(message));
    }
    return result;
}
bool Storage::saveAppData(const std::string &id, const std::string &value) {
    return validId(id) && value.size() <= 2048 && writeString(apps_, id.c_str(), value);
}
std::string Storage::appData(const std::string &id) {
    return validId(id) ? readString(apps_, id.c_str(), 2048) : std::string{};
}

bool Storage::eraseAppData(const std::string &id) {
    return validId(id) && eraseKey(apps_, id.c_str());
}

bool Worker::start() {
    jobs_ = xQueueCreate(1, sizeof(std::function<Result()> *));
    results_ = xQueueCreate(1, sizeof(Result *));
    return jobs_ && results_ && xTaskCreate(run, "qubit-net", 16384, this, 4, nullptr) == pdPASS;
}
bool Worker::submit(std::function<Result()> job) {
    if (!jobs_ || !results_) return false;
    auto *entry = new (std::nothrow) std::function<Result()>(std::move(job));
    if (entry && xQueueSend(jobs_, &entry, 0) == pdTRUE) return true;
    delete entry;
    return false;
}
bool Worker::poll(Result &result) {
    Result *entry = nullptr;
    if (!results_ || xQueueReceive(results_, &entry, 0) != pdTRUE) return false;
    result = std::move(*entry);
    delete entry;
    return true;
}
void Worker::run(void *context) {
    auto &worker = *static_cast<Worker *>(context);
    for (;;) {
        std::function<Result()> *entry = nullptr;
        xQueueReceive(worker.jobs_, &entry, portMAX_DELAY);
        std::unique_ptr<std::function<Result()>> job(entry);
        auto *result = new Result((*job)());
        xQueueSend(worker.results_, &result, portMAX_DELAY);
    }
}
bool startWifi() {
    if (nvs_flash_init() != ESP_OK || esp_netif_init() != ESP_OK || esp_event_loop_create_default() != ESP_OK) return false;
    wifiState = xEventGroupCreate();
    auto *wifiNetif = esp_netif_create_default_wifi_sta();
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    return wifiState && wifiNetif && esp_wifi_init(&config) == ESP_OK &&
           esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifiEvent, nullptr) == ESP_OK &&
           esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifiEvent, nullptr) == ESP_OK &&
           esp_wifi_set_storage(WIFI_STORAGE_RAM) == ESP_OK &&
           esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK && esp_wifi_start() == ESP_OK;
}
bool wifiConnected() {
    if (!wifiState || !(xEventGroupGetBits(wifiState) & gotIp)) return false;
    wifi_ap_record_t ap{};
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
}
Result findNetworks() {
    Result result;
    if (!wifiState || esp_wifi_scan_start(nullptr, true) != ESP_OK) {
        result.error = "Ошибка поиска Wi-Fi";
        return result;
    }
    uint16_t count = 24;
    std::vector<wifi_ap_record_t> found(count);
    if (esp_wifi_scan_get_ap_records(&count, found.data()) != ESP_OK) {
        esp_wifi_clear_ap_list();
        result.error = "Ошибка списка сетей";
        return result;
    }
    for (size_t i = 0; i < count; ++i) {
        const auto &ap = found[i];
        std::string ssid(reinterpret_cast<const char *>(ap.ssid), strnlen(reinterpret_cast<const char *>(ap.ssid), 32));
        if (ssid.empty() || std::any_of(result.networks.begin(), result.networks.end(),
                [&](const Network &network) { return network.ssid == ssid; })) continue;
        result.networks.push_back({std::move(ssid), ap.authmode != WIFI_AUTH_OPEN});
    }
    return result;
}
Result connectWifi(const std::string &ssid, const std::string &password) {
    Result result;
    if (!wifiState || ssid.empty() || ssid.size() > 32 || password.size() > 64 ||
        (!password.empty() && password.size() < 8)) {
        result.error = "Проверьте имя и пароль";
        return result;
    }
    esp_wifi_disconnect();
    for (int i = 0; i < 10 && wifiConnected(); ++i) vTaskDelay(pdMS_TO_TICKS(40));
    // Give the disconnect event time to drain before starting a new attempt.
    vTaskDelay(pdMS_TO_TICKS(150));
    xEventGroupClearBits(wifiState, gotIp | failed);
    wifi_config_t config{};
    memcpy(config.sta.ssid, ssid.data(), ssid.size());
    memcpy(config.sta.password, password.data(), password.size());
    config.sta.pmf_cfg.capable = true;
    if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK || esp_wifi_connect() != ESP_OK) {
        result.error = "Ошибка подключения";
        return result;
    }
    const auto flags = xEventGroupWaitBits(wifiState, gotIp | failed, pdFALSE, pdFALSE, pdMS_TO_TICKS(14000));
    if (!(flags & gotIp)) {
        esp_wifi_disconnect();
        result.error = "Wi-Fi недоступен";
    }
    return result;
}
} // namespace qubit
