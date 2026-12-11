#include "native_apps.hpp"
#include <charconv>
#include <cinttypes>
#include <cstdio>

namespace qubit {
namespace {
class Stopwatch final : public NativeApp {
public:
    void onOpen(AppContext &context) override {
        auto value = context.read();
        auto parsed = std::from_chars(value.data(), value.data() + value.size(), elapsed_);
        if (parsed.ec != std::errc{} || elapsed_ < 0 || elapsed_ > INT64_C(360000000000)) elapsed_ = 0;
        visible_ = elapsed_ / 100000;
    }
    void onClose(AppContext &context) override {
        context.save(std::to_string(visible_ * 100000));
    }
    void onKey(char key, int64_t now, AppContext &context) override {
        if (key == '5') {
            if (started_) {
                elapsed_ = (elapsed_ + now - started_) % INT64_C(360000000000);
                started_ = 0;
                context.save(std::to_string(elapsed_));
            } else started_ = now;
        }
        if (key == '*') {
            started_ = 0;
            elapsed_ = 0;
            context.save("0");
        }
        onTick(now, context);
    }
    bool onTick(int64_t now, AppContext &) override {
        int64_t next = (elapsed_ + (started_ ? now - started_ : 0)) / 100000 % 3600000;
        if (next == visible_) return false;
        visible_ = next;
        return true;
    }
    void draw(Canvas &canvas) const override {
        canvas.roundBox(6, 19, 116, 22, false);
        char value[32]{};
        snprintf(value, sizeof value, "%02" PRId64 ":%02" PRId64 ":%02" PRId64 ".%" PRId64,
            visible_ / 36000, (visible_ / 600) % 60, (visible_ / 10) % 60, visible_ % 10);
        canvas.center(6, 26, 116, value);
        canvas.center(6, 49, 116, started_ ? "5 Пауза    * Сброс" : "5 Старт    * Сброс");
    }
private:
    int64_t started_{}, elapsed_{}, visible_{};
};
} // namespace
std::unique_ptr<NativeApp> createStopwatch() { return std::make_unique<Stopwatch>(); }
} // namespace qubit
