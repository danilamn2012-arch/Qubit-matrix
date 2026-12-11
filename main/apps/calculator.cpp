#include "calculator_engine.hpp"
#include "native_apps.hpp"
#include <array>

namespace qubit {
namespace {
constexpr std::array<std::string_view, 6> actions{"+", "-", "x", "/", "+/-", "AC"};

class Calculator final : public NativeApp {
public:
    void onOpen(AppContext &context) override {
        initial_ = context.read();
        engine_.restore(initial_);
    }

    void onClose(AppContext &context) override {
        if (!engine_.error() && engine_.value() != initial_) context.save(engine_.value());
    }

    void onKey(char key, int64_t, AppContext &) override {
        if (key == 'C') {
            picking_ = !picking_;
            if (picking_) selected_ = 0;
            return;
        }
        if (picking_) {
            if (key == '4' || key == '2') selected_ = (selected_ + actions.size() - 1) % actions.size();
            if (key == '6' || key == '8') selected_ = (selected_ + 1) % actions.size();
            if (key == '5') {
                if (selected_ == 4) engine_.negate();
                else if (selected_ == 5) engine_.clear();
                else engine_.select(actions[selected_][0]);
                picking_ = false;
            }
            return;
        }
        if (key >= '0' && key <= '9') engine_.digit(key);
        else if (key == '*') engine_.decimal();
        else if (key == '#') engine_.erase();
        else if (key == 'D') engine_.equals();
    }

    void draw(Canvas &canvas) const override {
        if (engine_.operation())
            canvas.text(4, 15, engine_.left() + " " + engine_.operation(), 20);
        canvas.roundBox(2, 25, 124, 22, false);
        canvas.center(3, 32, 122, engine_.error() ? engine_.error() : engine_.value());
        if (!picking_) {
            canvas.center(2, 54, 124, "C Действия    D =");
            return;
        }
        for (size_t i = 0; i < actions.size(); ++i) {
            const int x = 2 + i * 21;
            const bool active = i == selected_;
            canvas.roundBox(x, 51, 19, 12, active);
            canvas.center(x, 54, 19, actions[i], !active);
        }
    }

private:
    CalculatorEngine engine_;
    std::string initial_;
    size_t selected_{};
    bool picking_{};
};
} // namespace

std::unique_ptr<NativeApp> createCalculator() { return std::make_unique<Calculator>(); }
} // namespace qubit
