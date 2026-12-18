#include <charconv>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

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
    int current_zone = 0;
    std::uint64_t total_count = 0;
    bool has_group = false;

    try {
        while (std::getline(std::cin, line)) {
            ++number;
            while (!line.empty() && (line.back() == '\r' || line.back() == '\t')) {
                line.pop_back();
            }
            if (line.empty()) {
                continue;
            }

            const std::string_view row = line;
            const auto tab = row.find('\t');
            if (tab == row.npos || tab == 0 || tab + 1 >= row.size() ||
                row.find('\t', tab + 1) != row.npos) {
                throw std::invalid_argument("expected zone<TAB>count");
            }

            const int zone = parse_field<int>(row.substr(0, tab));
            const auto count = parse_field<std::uint64_t>(row.substr(tab + 1));
            if (zone < 1 || count == 0) {
                throw std::invalid_argument("invalid zone or zero count");
            }

            if (!has_group || zone != current_zone) {
                if (has_group) {
                    std::cout << current_zone << ',' << total_count << '\n';
                }
                current_zone = zone;
                total_count = 0;
                has_group = true;
            }

            if (count > std::numeric_limits<std::uint64_t>::max() - total_count) {
                throw std::overflow_error("zone trip count overflow");
            }
            total_count += count;
        }

        if (!std::cin.eof() || std::cin.bad()) {
            throw std::runtime_error("read failed");
        }
        if (has_group) {
            std::cout << current_zone << ',' << total_count << '\n';
        }
        if (!std::cout.flush()) {
            throw std::runtime_error("write failed");
        }
    } catch (const std::exception& error) {
        std::cerr << "zone_reducer: line " << number << ": " << error.what() << '\n';
        return 2;
    }

    return 0;
}
