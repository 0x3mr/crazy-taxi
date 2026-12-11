// C++ std::thread thread-pool version of the taxi zone/hour aggregation.
// Fourth programming model (C++ threads/atomics), planned in the Phase 0 proposal.
//
// Design: a fixed pool of worker threads pulls tasks from a mutex/condition-variable
// queue. The input body is cut into newline-aligned chunks (several per worker).
//   Stage 1: one task per chunk parses its lines into a private vector.
//   Stage 2: one task per worker aggregates a strided set of chunks into a
//            thread-local DenseTable (no shared counters, no atomics in the hot loop).
// The main thread merges the per-worker tables. An std::atomic counts parsed
// records so progress/validation does not need a lock.
#include "analytics.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <functional>
#include <future>
#include <iostream>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

class ThreadPool {
public:
    explicit ThreadPool(unsigned n) {
        for (unsigned i = 0; i < n; ++i) workers_.emplace_back([this] { run(); });
    }
    ~ThreadPool() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& w : workers_) w.join();
    }
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    template <typename F>
    auto submit(F f) -> std::future<decltype(f())> {
        auto task = std::make_shared<std::packaged_task<decltype(f())()>>(std::move(f));
        auto fut = task->get_future();
        {
            std::lock_guard lock(mutex_);
            tasks_.emplace([task] { (*task)(); });
        }
        cv_.notify_one();
        return fut;
    }

private:
    void run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [this] { return stop_ || !tasks_.empty(); });
                if (stop_ && tasks_.empty()) return;
                job = std::move(tasks_.front());
                tasks_.pop();
            }
            job();
        }
    }

    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> tasks_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = false;
};

struct Options {
    std::filesystem::path input = "data/processed/taxi_2025_clean.csv";
    std::filesystem::path output = "results/thread_pool.csv";
    unsigned threads = 1;
    unsigned chunks_per_thread = 8;
};

Options parse_args(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg);
        const std::string val = argv[++i];
        if (arg == "--input") o.input = val;
        else if (arg == "--output") o.output = val;
        else if (arg == "--threads") o.threads = static_cast<unsigned>(std::stoi(val));
        else if (arg == "--chunks-per-thread") o.chunks_per_thread = static_cast<unsigned>(std::stoi(val));
        else throw std::runtime_error("Unknown option: " + arg);
    }
    if (o.threads < 1 || o.threads > 256) throw std::runtime_error("--threads must be between 1 and 256");
    if (o.chunks_per_thread < 1) throw std::runtime_error("--chunks-per-thread must be >= 1");
    return o;
}

std::vector<std::string_view> split(std::string_view body, std::size_t pieces) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    for (std::size_t k = 1; k <= pieces && start < body.size(); ++k) {
        std::size_t end = body.size() * k / pieces;
        if (k < pieces) {
            if (end <= start) continue;
            const auto nl = body.find('\n', end - 1);
            end = nl == std::string_view::npos ? body.size() : nl + 1;
        } else {
            end = body.size();
        }
        out.push_back(body.substr(start, end - start));
        start = end;
    }
    return out;
}

double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const Options o = parse_args(argc, argv);
        const auto t0 = std::chrono::steady_clock::now();

        std::size_t body_offset = 0;
        const std::string text = taxi::read_file(o.input, body_offset);
        const std::string_view body = std::string_view(text).substr(body_offset);
        const double read_ms = ms_since(t0);

        ThreadPool pool(o.threads);

        // Stage 1: parse chunks in parallel.
        const auto t1 = std::chrono::steady_clock::now();
        const auto chunks = split(body, std::size_t{o.threads} * o.chunks_per_thread);
        std::vector<std::vector<taxi::Trip>> parsed(chunks.size());
        std::atomic<std::uint64_t> records{0};
        {
            std::vector<std::future<void>> done;
            for (std::size_t i = 0; i < chunks.size(); ++i)
                done.push_back(pool.submit([&, i] {
                    parsed[i].reserve(taxi::line_count(chunks[i]));
                    taxi::parse_range(chunks[i], parsed[i], 2);
                    records.fetch_add(parsed[i].size(), std::memory_order_relaxed);
                }));
            for (auto& f : done) f.get();  // rethrows parse errors
        }
        const double parse_ms = ms_since(t1);

        // Stage 2: thread-local aggregation, then a serial merge.
        const auto t2 = std::chrono::steady_clock::now();
        int lo = INT_MAX, hi = INT_MIN;
        bool dense = true;
        for (const auto& p : parsed) {
            int a = 0, b = 0;
            if (p.empty()) continue;
            if (!taxi::dense_range(p, a, b)) { dense = false; break; }
            lo = std::min(lo, a);
            hi = std::max(hi, b);
        }
        if (dense && lo <= hi &&
            static_cast<std::size_t>(hi - lo + 1) * taxi::kHours > taxi::kMaxDenseBins) dense = false;

        taxi::Results results;
        if (dense && lo <= hi) {
            std::vector<std::future<taxi::DenseTable>> parts;
            for (unsigned w = 0; w < o.threads; ++w)
                parts.push_back(pool.submit([&, w] {
                    taxi::DenseTable table(lo, hi);
                    for (std::size_t i = w; i < parsed.size(); i += o.threads)
                        for (const auto& t : parsed[i]) table.add(t);
                    return table;
                }));
            taxi::DenseTable total(lo, hi);
            for (auto& f : parts) total.merge(f.get());
            results = total.to_results();
        } else {
            std::vector<std::future<taxi::Results>> parts;
            for (unsigned w = 0; w < o.threads; ++w)
                parts.push_back(pool.submit([&, w] {
                    taxi::Results local;
                    for (std::size_t i = w; i < parsed.size(); i += o.threads) taxi::merge(local, taxi::aggregate_map(parsed[i]));
                    return local;
                }));
            for (auto& f : parts) taxi::merge(results, f.get());
        }
        const double aggregation_ms = ms_since(t2);

        const auto t3 = std::chrono::steady_clock::now();
        taxi::write_results(o.output, results);
        const double writing_ms = ms_since(t3);

        std::cout << "threads=" << o.threads << '\n'
                  << "records=" << records.load() << '\n'
                  << "groups=" << results.size() << '\n'
                  << "strategy=" << (dense ? "dense" : "map") << '\n'
                  << "read_ms=" << read_ms << '\n'
                  << "parse_ms=" << parse_ms << '\n'
                  << "aggregation_ms=" << aggregation_ms << '\n'
                  << "writing_ms=" << writing_ms << '\n'
                  << "end_to_end_ms=" << ms_since(t0) << '\n'
                  << "output=" << o.output.string() << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "thread_pool: " << e.what() << '\n';
        return 1;
    }
}
