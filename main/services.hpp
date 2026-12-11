#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "nvs.h"

namespace qubit {
inline constexpr char defaultUrl[] = "https://routerai.ru/api/v1";
inline constexpr char defaultModel[] = "deepseek/deepseek-v4.1-flash-1017";
inline constexpr char targetName[] = "qubit-esp32s3-16mb-v1";

struct Settings {
    std::string ssid, password, url = defaultUrl, key, model = defaultModel;
    int panel = 0, brightness = 65;
    std::vector<std::string> installed;
    std::string pendingApp, pendingVersion, pendingRemoval;
};

struct Source {
    std::string title, url, excerpt;
};
struct Message {
    bool user = false;
    std::string text;
    std::vector<Source> sources;
};

struct AppOffer { std::string id, name, summary; };
struct FirmwareRelease {
    std::string version, sha256;
    size_t size = 0;
};
struct Catalog {
    FirmwareRelease latest;
    std::vector<FirmwareRelease> history;
    std::vector<AppOffer> apps;
};
struct Network { std::string ssid; bool locked; };
struct Result {
    std::string error;
    std::vector<Network> networks;
    Message answer;
    Catalog catalog;
};

class Storage {
public:
    bool open();
    Settings loadSettings();
    bool saveSettings(const Settings &settings);
    std::vector<Message> loadChat();
    bool saveChat(const std::vector<Message> &messages);
    std::string defaultKey();
    bool saveAppData(const std::string &id, const std::string &value);
    std::string appData(const std::string &id);
    bool eraseAppData(const std::string &id);
    bool requestFactoryReset(int panel);
private:
    bool finishFactoryReset();
    nvs_handle_t config_{}, defaults_{}, apps_{}, maintenance_{};
};

class Worker {
public:
    bool start();
    bool submit(std::function<Result()> job);
    bool poll(Result &result);
private:
    static void run(void *context);
    QueueHandle_t jobs_{}, results_{};
};

bool startWifi();
bool wifiConnected();
Result findNetworks();
Result connectWifi(const std::string &ssid, const std::string &pass);
bool validProvider(const std::string &url);
std::string origin(const std::string &url);
Result askModel(const Settings &settings, const std::vector<Message> &messages, bool manualWiki);
Result readCatalog();
enum class UpdatePolicy { UpgradeOnly, AllowOlder };
Result downloadUpdate(const FirmwareRelease &release, UpdatePolicy policy,
                      const std::function<void(int)> &progress);
std::string firmwareVersion();
bool validId(const std::string &id);
bool newerVersion(const std::string &candidate, const std::string &current);
} // namespace qubit
