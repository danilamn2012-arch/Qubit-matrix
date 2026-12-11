#pragma once
#include "display.hpp"
#include "services.hpp"
#include <memory>
#include <span>
#include <utility>

namespace qubit {
class AppContext {
public:
    AppContext(Storage &storage, std::string id) : storage_(storage), id_(std::move(id)) {}
    std::string read() { return storage_.appData(id_); }
    bool save(const std::string &value) { return storage_.saveAppData(id_, value); }
private:
    Storage &storage_;
    std::string id_;
};
class NativeApp {
public:
    virtual ~NativeApp() = default;
    virtual void onOpen(AppContext &) {}
    virtual void onClose(AppContext &) {}
    virtual void onKey(char key, int64_t now, AppContext &context) = 0;
    virtual bool onTick(int64_t, AppContext &) { return false; }
    virtual void draw(Canvas &canvas) const = 0;
};
struct NativeSpec {
    const char *id;
    const char *name;
    std::unique_ptr<NativeApp> (*create)();
};
std::span<const NativeSpec> nativeApps();
const NativeSpec *findApp(const std::string &id);
} // namespace qubit
