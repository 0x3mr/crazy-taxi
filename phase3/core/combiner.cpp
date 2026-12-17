// Both standalone CMake targets use the same grouped reader and overflow checks.
#define TAXI_COMBINER
#include "reducer.cpp"

int main() {
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);
    return aggregate("combiner", [](const std::string& key, const taxi::Aggregate& group) {
        std::cout << key << '\t' << group.trip_count << ',' << group.total_distance << '\n';
    });
}
