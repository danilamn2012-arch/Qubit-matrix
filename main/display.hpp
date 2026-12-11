#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "driver/i2c_master.h"

namespace qubit {

uint32_t readGlyph(std::string_view text, size_t &index);
size_t glyphCount(std::string_view text);
std::string tail(std::string_view text, size_t count);
void deleteGlyph(std::string &text);
std::vector<std::string> wrap(std::string_view text, size_t width);

class Canvas {
public:
    static constexpr int width = 128;
    static constexpr int height = 64;
    void clear();
    void pixel(int x, int y, bool ink = true);
    void box(int x, int y, int w, int h, bool ink = true);
    void roundBox(int x, int y, int w, int h, bool fill, bool ink = true);
    void text(int x, int y, std::string_view value, int limit = 21, bool ink = true);
    void center(int x, int y, int w, std::string_view value, bool ink = true);
    const std::array<uint8_t, 1024> &pixels() const { return pixels_; }
private:
    std::array<uint8_t, 1024> pixels_{};
};

enum class Panel : int { Sh1107 = 0, Ssd1306, Sh1106, Sh1107Flipped };

class Display {
public:
    bool start(Panel panel, int brightness);
    bool draw(const Canvas &canvas);
    uint8_t address() const { return address_; }
private:
    bool write(uint8_t kind, const uint8_t *bytes, size_t count);
    i2c_master_bus_handle_t bus_{};
    i2c_master_dev_handle_t device_{};
    uint8_t address_{};
    Panel panel_{};
    bool invalidated_ = true;
    std::array<uint8_t, 1024> sent_{};
};

class Keypad {
public:
    void start();
    char poll(int64_t now);
private:
    char scanned_{};
    char pressed_{};
    int64_t changed_{};
    int64_t repeat_{};
};

} // namespace qubit
