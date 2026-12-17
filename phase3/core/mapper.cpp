#include "analytics.hpp"

#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);

    std::string line;
    std::size_t number = 0;
    while (std::getline(std::cin, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line == taxi::kInputHeader) continue;
        try {
            const auto trip = taxi::parse_line(line);
            std::cout << trip.pickup_zone << ',' << trip.hour << "\t1," << trip.distance << '\n';
        } catch (const std::invalid_argument& error) {
            std::cerr << "mapper: line " << number << ": " << error.what() << '\n';
            return 2;
        }
    }
    if (!std::cin.eof() || std::cin.bad() || !std::cout.flush()) {
        std::cerr << "mapper: stream error\n";
        return 2;
    }
}
