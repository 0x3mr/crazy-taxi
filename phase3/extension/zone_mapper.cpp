#include "analytics.hpp"

#include <charconv>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

constexpr std::string_view kOutputHeader =
    "pickup_zone_id,hour_of_day,trip_count,total_distance,average_distance";

template <typename T>
T parse_field(std::string_view text) {
    T value{};
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        throw std::invalid_argument("invalid numeric field");
    }
    return value;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    std::string line;
    std::size_t number = 0;

    while (std::getline(std::cin, line)) {
        ++number;
        while (!line.empty() && (line.back() == '\r' || line.back() == '\t')) {
            line.pop_back();
        }
        if (line.empty() || line == kOutputHeader) {
            continue;
        }

        try {
            const std::string_view row = line;
            const auto c1 = row.find(',');
            const auto c2 = (c1 == row.npos) ? row.npos : row.find(',', c1 + 1);
            const auto c3 = (c2 == row.npos) ? row.npos : row.find(',', c2 + 1);
            const auto c4 = (c3 == row.npos) ? row.npos : row.find(',', c3 + 1);
            if (c4 == row.npos || row.find(',', c4 + 1) != row.npos) {
                throw std::invalid_argument("expected zone,hour,count,total_distance,average_distance");
            }

            const int zone = parse_field<int>(row.substr(0, c1));
            const int hour = parse_field<int>(row.substr(c1 + 1, c2 - c1 - 1));
            const auto count = parse_field<std::uint64_t>(row.substr(c2 + 1, c3 - c2 - 1));
            if (zone < 1 || hour < 0 || hour > 23 || count == 0) {
                throw std::invalid_argument("out-of-range zone, hour, or trip count");
            }

            std::cout << zone << '\t' << count << '\n';
        } catch (const std::invalid_argument& error) {
            std::cerr << "zone_mapper: line " << number << ": " << error.what() << '\n';
            return 2;
        }
    }

    if (!std::cin.eof() || std::cin.bad() || !std::cout.flush()) {
        std::cerr << "zone_mapper: stream error\n";
        return 2;
    }
    return 0;
}
