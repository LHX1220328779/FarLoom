#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>

namespace content_counter {
constexpr unsigned sequence_bits = 20;
constexpr uint32_t modulus = 1U << sequence_bits;
constexpr unsigned checksum_bits = 8;
constexpr unsigned data_cells = sequence_bits + checksum_bits;
constexpr unsigned columns = data_cells + 2;
constexpr unsigned cell_size = 12;
constexpr unsigned border = 4;
constexpr unsigned width = columns * cell_size + 2 * border;
constexpr unsigned height = 2 * cell_size + 2 * border;
constexpr unsigned sample_side = 4;
using Cells = std::array<unsigned, 2 * columns>;

enum class Error { none, calibration, ambiguous, complement, checksum };
struct Decoded {
    Error error = Error::none;
    uint32_t sequence = 0;
    unsigned black = 0, white = 0, margin = 0;
    bool valid() const { return error == Error::none; }
};

// Values are means of the central 4x4 luma pixels in each 12x12 cell.
// The second row complements the first; two reference cells calibrate each row.
inline Decoded decode(const Cells& cells) {
    Decoded out;
    const unsigned black0 = cells[data_cells], black1 = cells[columns + data_cells];
    const unsigned white0 = cells[data_cells + 1], white1 = cells[columns + data_cells + 1];
    out.black = (black0 + black1) / 2;
    out.white = (white0 + white1) / 2;
    if (*std::max_element(cells.begin(), cells.end()) > 255 ||
        out.white < out.black + 100 ||
        std::abs(int(black0) - int(black1)) > 32 ||
        std::abs(int(white0) - int(white1)) > 32) {
        out.error = Error::calibration;
        return out;
    }
    const int contrast = int(out.white - out.black);
    out.margin = 255;
    std::array<unsigned, data_cells> bits{};
    for (unsigned column = 0; column < data_cells; ++column) {
        unsigned decoded[2]{};
        for (unsigned row = 0; row < 2; ++row) {
            const int scaled = (int(cells[row * columns + column]) - int(out.black)) * 256;
            if (scaled <= contrast * 64) decoded[row] = 0;
            else if (scaled >= contrast * 192) decoded[row] = 1;
            else {
                out.error = Error::ambiguous;
                return out;
            }
            const unsigned margin = std::min(255, std::abs(scaled / contrast - 128));
            out.margin = std::min(out.margin, margin);
        }
        if (decoded[0] == decoded[1]) {
            out.error = Error::complement;
            return out;
        }
        bits[column] = decoded[0];
    }
    for (unsigned bit = 0; bit < sequence_bits; ++bit) out.sequence |= bits[bit] << bit;
    unsigned check = 0;
    for (unsigned bit = 0; bit < checksum_bits; ++bit) check |= bits[sequence_bits + bit] << bit;
    if (check != out.sequence % 251) out.error = Error::checksum;
    return out;
}

enum class Change { first, duplicate, forward, discontinuity };
struct Transition { Change change; uint32_t unobserved_ids; };
class Tracker {
    bool initialized_ = false;
    uint32_t previous_ = 0;
public:
    Transition observe(uint32_t value) {
        if (!initialized_) {
            initialized_ = true;
            previous_ = value;
            return {Change::first, 0};
        }
        const uint32_t delta = (value - previous_) & (modulus - 1);
        previous_ = value;
        if (!delta) return {Change::duplicate, 0};
        if (delta >= modulus / 2) return {Change::discontinuity, 0};
        return {Change::forward, delta - 1};
    }
};

// Feed this filter graph to the existing FFplay lavfi source. Generic enable
// evaluates n on every input frame, including disabled frames; it drops none.
inline std::string filter(unsigned x, unsigned y) {
    std::ostringstream result;
    auto box = [&](unsigned left, unsigned top, unsigned w, unsigned h,
                   const char* color, const std::string& enable = {}) {
        if (result.tellp() > 0) result << ',';
        result << "drawbox=x=" << left << ":y=" << top << ":w=" << w << ":h=" << h
               << ":color=" << color << ":t=fill";
        if (!enable.empty()) result << ":enable='" << enable << "'";
    };
    box(x, y, width, height, "black");
    for (unsigned column = 0; column < data_cells; ++column) {
        const unsigned bit = column < sequence_bits ? column : column - sequence_bits;
        const std::string value = column < sequence_bits ? "n" : "mod(mod(n,1048576),251)";
        const std::string expression = "mod(floor(" + value + "/" + std::to_string(1U << bit) + "),2)";
        box(x + border + column * cell_size, y + border, cell_size, cell_size, "white", expression);
        box(x + border + column * cell_size, y + border + cell_size, cell_size, cell_size,
            "white", "not(" + expression + ")");
    }
    box(x + border + (data_cells + 1) * cell_size, y + border,
        cell_size, 2 * cell_size, "white");
    return result.str();
}
} // namespace content_counter
