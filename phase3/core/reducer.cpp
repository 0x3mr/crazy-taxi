#include "analytics.hpp"

#include <charconv>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
template <typename T>
T field(std::string_view text) {
    T value{};
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::invalid_argument("invalid numeric field");
    return value;
}

template <typename Emit>
int aggregate(const char* program, Emit emit) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    std::string line, key;
    taxi::Aggregate group;
    std::size_t number = 0;
    try {
        while (std::getline(std::cin, line)) {
            ++number;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const std::string_view row = line;
            const auto tab = row.find('\t');
            const auto comma = row.find(',');
            const auto split = row.find(',', tab);
            if (comma >= tab || split == row.npos)
                throw std::invalid_argument("expected zone,hour<TAB>count,sum");

            const int zone = field<int>(row.substr(0, comma));
            const int hour = field<int>(row.substr(comma + 1, tab - comma - 1));
            const auto count = field<std::uint64_t>(row.substr(tab + 1, split - tab - 1));
            const double sum = field<double>(row.substr(split + 1));
            if (!count || !taxi::valid({zone, hour, sum}))
                throw std::invalid_argument("invalid partial aggregate");

            const auto next = row.substr(0, tab);
            if (key != next) {
                if (group.trip_count) emit(key, group);
                key = next;
                group = {};
            }
            if (count > std::numeric_limits<std::uint64_t>::max() - group.trip_count ||
                !std::isfinite(group.total_distance + sum))
                throw std::overflow_error("aggregate overflow");
            group.trip_count += count;
            group.total_distance += sum;
        }
        if (!std::cin.eof() || std::cin.bad()) throw std::runtime_error("read failed");
        if (group.trip_count) emit(key, group);
        if (!std::cout.flush()) throw std::runtime_error("write failed");
    } catch (const std::exception& error) {
        std::cerr << program << ": line " << number << ": " << error.what() << '\n';
        return 2;
    }
    return 0;
}
}  // namespace

#ifndef TAXI_COMBINER
int main() {
    std::cout << std::fixed << std::setprecision(10);
    return aggregate("reducer", [](const std::string& key, const taxi::Aggregate& group) {
        std::cout << key << ',' << group.trip_count << ',' << group.total_distance << ','
                  << group.average_distance() << '\n';
    });
}
#endif
