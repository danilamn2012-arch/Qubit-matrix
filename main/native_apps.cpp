#include "native_apps.hpp"
#include <array>

namespace qubit {
#ifdef QUBIT_STOPWATCH
std::unique_ptr<NativeApp> createStopwatch();
#endif

std::span<const NativeSpec> nativeApps() {
#ifdef QUBIT_STOPWATCH
    static constexpr NativeSpec list[] = {{"stopwatch", "Секундомер", createStopwatch}};
#else
    static constexpr std::array<NativeSpec, 0> list{};
#endif
    return list;
}
const NativeSpec *findApp(const std::string &id) {
    for (const auto &spec : nativeApps())
        if (spec.id == id) return &spec;
    return nullptr;
}
} // namespace qubit
