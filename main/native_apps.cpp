#include "native_apps.hpp"

namespace qubit {
#ifdef QUBIT_STOPWATCH
std::unique_ptr<NativeApp> createStopwatch();
#endif
std::unique_ptr<NativeApp> createCalculator();

std::span<const NativeSpec> nativeApps() {
    static constexpr NativeSpec list[] = {
#ifdef QUBIT_STOPWATCH
        {"stopwatch", "Секундомер", createStopwatch},
#endif
        {"calculator", "Калькулятор", createCalculator},
    };
    return list;
}
const NativeSpec *findApp(const std::string &id) {
    for (const auto &spec : nativeApps())
        if (spec.id == id) return &spec;
    return nullptr;
}
} // namespace qubit
