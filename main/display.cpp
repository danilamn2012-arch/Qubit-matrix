#include "display.hpp"
#include "Glyphs.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include <algorithm>
#include <cstring>

namespace qubit {
uint32_t readGlyph(std::string_view text, size_t &i) {
    auto first = static_cast<unsigned char>(text[i++]);
    if (first < 0x80) return first;
    unsigned extra = first >= 0xf0 ? 3 : first >= 0xe0 ? 2 : first >= 0xc2 ? 1 : 0;
    if (!extra || first > 0xf4 || i + extra > text.size()) return '?';
    uint32_t cp = first & (0x7f >> (extra + 1));
    for (unsigned j = 0; j < extra; ++j) {
        auto b = static_cast<unsigned char>(text[i]);
        if ((b & 0xc0) != 0x80) return '?';
        ++i;
        cp = (cp << 6) | (b & 0x3f);
    }
    return cp;
}

size_t glyphCount(std::string_view text) {
    size_t count = 0;
    for (size_t i = 0; i < text.size(); ++count) readGlyph(text, i);
    return count;
}

std::string tail(std::string_view text, size_t count) {
    size_t remove = glyphCount(text);
    size_t i = 0;
    while (remove > count) { readGlyph(text, i); --remove; }
    return std::string(text.substr(i));
}

void deleteGlyph(std::string &text) {
    if (text.empty()) return;
    size_t i = text.size() - 1;
    while (i && (static_cast<unsigned char>(text[i]) & 0xc0) == 0x80) --i;
    text.resize(i);
}

std::vector<std::string> wrap(std::string_view text, size_t width) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size()) {
        size_t cursor = start, end = start, space = std::string_view::npos;
        size_t count = 0;
        while (cursor < text.size() && count < width) {
            end = cursor;
            uint32_t cp = readGlyph(text, cursor);
            if (cp == '\n') break;
            if (cp == ' ') space = end;
            ++count;
            end = cursor;
        }
        if (count == width && cursor < text.size()) {
            if (text[cursor] == '\n' || text[cursor] == ' ') ++cursor;
            else if (space != std::string_view::npos && space > start) { end = space; cursor = space + 1; }
        }
        lines.emplace_back(text.substr(start, end - start));
        start = cursor;
        while (start < text.size() && text[start] == ' ') ++start;
    }
    return lines;
}

void Canvas::clear() { pixels_.fill(0); }
void Canvas::pixel(int x, int y, bool ink) {
    if (x < 0 || y < 0 || x >= width || y >= height) return;
    uint8_t mask = 1u << (y & 7);
    auto &byte = pixels_[x + (y / 8) * width];
    if (ink) byte |= mask;
    else byte &= ~mask;
}
void Canvas::box(int x, int y, int w, int h, bool ink) {
    for (int dy = 0; dy < h; ++dy)
        for (int dx = 0; dx < w; ++dx) pixel(x + dx, y + dy, ink);
}
void Canvas::roundBox(int x, int y, int w, int h, bool fill, bool ink) {
    if (w < 4 || h < 4) return;
    for (int row = 0; row < h; ++row) {
        int inset = row == 0 || row == h - 1 ? 2 : row == 1 || row == h - 2 ? 1 : 0;
        if (fill || row == 0 || row == h - 1) box(x + inset, y + row, w - inset * 2, 1, ink);
        else {
            pixel(x + inset, y + row, ink);
            pixel(x + w - inset - 1, y + row, ink);
        }
    }
}
void Canvas::text(int x, int y, std::string_view value, int limit, bool ink) {
    for (size_t i = 0; i < value.size() && limit-- > 0; x += 6) {
        uint32_t cp = readGlyph(value, i);
        if (cp == '\n' || cp == '\r') break;
        if (cp == 0x2013 || cp == 0x2014 || cp == 0x2212) cp = '-';
        if (cp == 0x2019) cp = '\'';
        if (cp == 0xab || cp == 0xbb || cp == 0x201c || cp == 0x201d) cp = '"';
        if (cp == 0xa0 || cp == '\t') cp = ' ';
        if (cp == 0x2026) cp = '.';
        const uint8_t *pattern = AsciiGlyphs['?' - 32];
        if (cp >= 32 && cp <= 126) pattern = AsciiGlyphs[cp - 32];
        if (cp >= 0x410 && cp <= 0x44f) pattern = RussianGlyphs[cp - 0x410];
        if (cp == 0x401 || cp == 0x451) pattern = RussianGlyphs[64 + (cp == 0x451)];
        for (int col = 0; col < 5; ++col)
            for (int bit = 0; bit < 8; ++bit)
                if (pattern[col] & (1u << bit)) pixel(x + col, y + bit, ink);
    }
}
void Canvas::center(int x, int y, int w, std::string_view value, bool ink) {
    int count = std::min(int(glyphCount(value)), w / 6);
    text(x + (w - count * 6) / 2, y, value, count, ink);
}

bool Display::write(uint8_t kind, const uint8_t *bytes, size_t count) {
    uint8_t packet[129];
    packet[0] = kind;
    memcpy(packet + 1, bytes, count);
    return i2c_master_transmit(device_, packet, count + 1, 25) == ESP_OK;
}

bool Display::start(Panel panel, int brightness) {
    panel_ = panel;
    invalidated_ = true;
    if (!bus_) {
        i2c_master_bus_config_t config{};
        config.i2c_port = I2C_NUM_0;
        config.sda_io_num = GPIO_NUM_4;
        config.scl_io_num = GPIO_NUM_5;
        config.clk_source = I2C_CLK_SRC_DEFAULT;
        config.glitch_ignore_cnt = 7;
        config.flags.enable_internal_pullup = true;
        if (i2c_new_master_bus(&config, &bus_) != ESP_OK) return false;
    }
    if (device_) {
        i2c_master_bus_rm_device(device_);
        device_ = nullptr;
    }
    address_ = 0;
    for (uint8_t candidate : {0x3c, 0x3d}) {
        if (i2c_master_probe(bus_, candidate, 20) != ESP_OK) continue;
        i2c_device_config_t config{};
        config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        config.device_address = candidate;
        config.scl_speed_hz = 400000;
        if (i2c_master_bus_add_device(bus_, &config, &device_) == ESP_OK) address_ = candidate;
        break;
    }
    if (!address_) return false;
    const auto contrast = uint8_t(1 + std::clamp(brightness, 0, 100) * 254 / 100);
    if (panel == Panel::Sh1107 || panel == Panel::Sh1107Flipped) {
        const uint8_t commands[] = {0xae, 0xd5, 0x51, 0x20, 0xd3, 0x00, 0xdc, 0x00,
            0xa0, 0xc0, 0xa8, 0x7f, 0xad, 0x8b, 0x81, contrast, 0xd9, 0x22,
            0xdb, 0x35, 0xa4, 0xa6, 0xaf};
        return write(0, commands, sizeof commands);
    }
    const uint8_t begin[] = {0xae, 0xd5, 0x80, 0xa8, 0x3f, 0xd3, 0x00, 0x40};
    const uint8_t end[] = {0xa1, 0xc8, 0xda, 0x12, 0x81, contrast, 0xd9, 0x1f,
        0xdb, 0x40, 0xa4, 0xa6, 0xaf};
    const uint8_t ssd[] = {0x8d, 0x14, 0x20, 0x02};
    const uint8_t sh[] = {0xad, 0x8b};
    return write(0, begin, sizeof begin) &&
           (panel == Panel::Sh1106 ? write(0, sh, sizeof sh) : write(0, ssd, sizeof ssd)) &&
           write(0, end, sizeof end);
}

bool Display::draw(const Canvas &canvas) {
    if (!device_) return false;
    const auto &pixels = canvas.pixels();
    const bool rotated = panel_ == Panel::Sh1107 || panel_ == Panel::Sh1107Flipped;
    const int columns = rotated ? 64 : 128;
    const int pages = rotated ? 16 : 8;
    for (int page = 0; page < pages; ++page) {
        uint8_t block[128]{};
        if (!rotated) memcpy(block, pixels.data() + page * columns, columns);
        else for (int col = 0; col < columns; ++col)
            for (int bit = 0; bit < 8; ++bit) {
                int x = page * 8 + bit, y = 63 - col;
                if (panel_ == Panel::Sh1107Flipped) { x = 127 - x; y = 63 - y; }
                if (pixels[x + (y / 8) * 128] & (1 << (y & 7))) block[col] |= 1 << bit;
            }
        uint8_t *cached = sent_.data() + page * columns;
        if (!invalidated_ && memcmp(cached, block, columns) == 0) continue;
        const uint8_t cursor[] = {uint8_t(0xb0 | page), uint8_t(panel_ == Panel::Sh1106 ? 2 : 0), 0x10};
        if (!write(0, cursor, sizeof cursor) || !write(0x40, block, columns)) {
            invalidated_ = true;
            return false;
        }
        memcpy(cached, block, columns);
    }
    invalidated_ = false;
    return true;
}

static constexpr gpio_num_t rows[] = {GPIO_NUM_6, GPIO_NUM_7, GPIO_NUM_8, GPIO_NUM_9};
static constexpr gpio_num_t cols[] = {GPIO_NUM_10, GPIO_NUM_11, GPIO_NUM_12, GPIO_NUM_13};
void Keypad::start() {
    for (auto pin : rows) {
        gpio_reset_pin(pin);
        gpio_set_level(pin, 1);
        gpio_set_direction(pin, GPIO_MODE_OUTPUT_OD);
    }
    for (auto pin : cols) {
        gpio_reset_pin(pin);
        gpio_set_direction(pin, GPIO_MODE_INPUT);
        gpio_set_pull_mode(pin, GPIO_PULLUP_ONLY);
    }
}
char Keypad::poll(int64_t now) {
    constexpr char matrix[] = "123A456B789C*0#D";
    char key = 0;
    int hits = 0;
    for (int row = 0; row < 4; ++row) {
        gpio_set_level(rows[row], 0);
        esp_rom_delay_us(10);
        for (int col = 0; col < 4; ++col)
            if (!gpio_get_level(cols[col])) { key = matrix[row * 4 + col]; ++hits; }
        gpio_set_level(rows[row], 1);
    }
    if (hits != 1) key = 0;
    if (key != scanned_) { scanned_ = key; changed_ = now; }
    if (scanned_ != pressed_ && now - changed_ >= 24000) {
        pressed_ = scanned_;
        repeat_ = now + 420000;
        return pressed_;
    }
    if (pressed_ && pressed_ == scanned_ && strchr("2468*", pressed_) && now >= repeat_) {
        repeat_ = now + 110000;
        return pressed_;
    }
    return 0;
}
} // namespace qubit
