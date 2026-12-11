#include <mpi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

// Message sizes in bytes, including 101,760 B (6,360 bins * 16 B) matching
// DenseTable reduction payloads and larger buffers where bandwidth dominates.
constexpr std::array<int, 5> kMessageSizes{
    101760, 262144, 1048576, 4194304, 16777216
};

int parse_positive_int(const std::string& value, bool allow_zero) {
    std::size_t consumed = 0;
    const long n = std::stol(value, &consumed);
    if (consumed != value.size() || n < (allow_zero ? 0 : 1) ||
        n > std::numeric_limits<int>::max()) {
        throw std::runtime_error("invalid integer argument: " + value);
    }
    return static_cast<int>(n);
}

double median_of(std::vector<double> values) {
    if (values.empty()) {
        throw std::runtime_error("cannot compute median of empty sample vector");
    }
    std::sort(values.begin(), values.end());
    const std::size_t mid = values.size() / 2;
    if (values.size() % 2 == 1) {
        return values[mid];
    }
    return 0.5 * (values[mid - 1] + values[mid]);
}

// Deterministic CPU-bound computation independent of the MPI communication
// buffers, simulating local trip parsing/aggregation work during transfer.
double independent_compute(int compute_iters) {
    double acc = 1.000001;
    for (int i = 0; i < compute_iters; ++i) {
        acc = acc * 1.0000001 + 0.0000003 * static_cast<double>(i & 255);
        if (acc > 1e6) {
            acc *= 1e-6;
        }
    }
    return acc;
}

void verify_buffer(const std::vector<char>& recv_buf, int bytes, char expected) {
    for (int i = 0; i < bytes; i += 4096) {
        if (recv_buf[static_cast<std::size_t>(i)] != expected) {
            throw std::runtime_error("MPI overlap verification failed");
        }
    }
    if (bytes > 0 && recv_buf[static_cast<std::size_t>(bytes - 1)] != expected) {
        throw std::runtime_error("MPI overlap verification failed at tail");
    }
}

void exchange_blocking(
    int rank,
    const std::vector<char>& send_buf,
    std::vector<char>& recv_buf,
    int bytes
) {
    const int peer = 1 - rank;
    const int send_tag = (rank == 0) ? 0 : 1;
    const int recv_tag = (rank == 0) ? 1 : 0;

    // Symmetric bidirectional exchange avoids half-duplex serialization skew
    // between rank 0 and rank 1 when paired with computation.
    MPI_Sendrecv(
        send_buf.data(), bytes, MPI_BYTE, peer, send_tag,
        recv_buf.data(), bytes, MPI_BYTE, peer, recv_tag,
        MPI_COMM_WORLD, MPI_STATUS_IGNORE
    );
}

void exchange_nonblocking_with_compute(
    int rank,
    const std::vector<char>& send_buf,
    std::vector<char>& recv_buf,
    int bytes,
    int compute_iters,
    volatile double& sink
) {
    const int peer = 1 - rank;
    const int send_tag = (rank == 0) ? 0 : 1;
    const int recv_tag = (rank == 0) ? 1 : 0;

    MPI_Request requests[2]{};
    MPI_Irecv(recv_buf.data(), bytes, MPI_BYTE, peer, recv_tag, MPI_COMM_WORLD, &requests[0]);
    MPI_Isend(send_buf.data(), bytes, MPI_BYTE, peer, send_tag, MPI_COMM_WORLD, &requests[1]);

    // Overlap independent computation while non-blocking communication progresses.
    sink = independent_compute(compute_iters);

    MPI_Waitall(2, requests, MPI_STATUSES_IGNORE);
}

template <typename Fn>
double measure_sample_ms(int iterations, Fn&& fn) {
    // Synchronize both ranks before the timed interval; keep barriers outside.
    MPI_Barrier(MPI_COMM_WORLD);
    const double start = MPI_Wtime();
    for (int i = 0; i < iterations; ++i) {
        fn();
    }
    const double local_ms =
        (MPI_Wtime() - start) * 1000.0 / static_cast<double>(iterations);
    MPI_Barrier(MPI_COMM_WORLD);

    double max_ms = 0.0;
    MPI_Allreduce(&local_ms, &max_ms, 1, MPI_DOUBLE, MPI_MAX, MPI_COMM_WORLD);
    return max_ms;
}

}  // namespace

int main(int argc, char** argv) {
    if (MPI_Init(&argc, &argv) != MPI_SUCCESS) {
        return 1;
    }

    int rank = 0;
    int ranks = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &ranks);

    try {
        int warmup = 20;
        int samples = 9;
        int iterations = 100;
        int compute_iters = 500000;
        std::filesystem::path output = "results/phase2/overlap_study.csv";

        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--help") {
                if (rank == 0) {
                    std::cout << "mpi_overlap [--warmup N] [--samples N] "
                                 "[--iterations N] [--compute-iters N] "
                                 "[--output PATH]\n";
                }
                MPI_Finalize();
                return 0;
            }
            if (i + 1 == argc) {
                throw std::runtime_error("missing value for " + arg);
            }
            const std::string value = argv[++i];
            if (arg == "--warmup") {
                warmup = parse_positive_int(value, true);
            } else if (arg == "--samples") {
                samples = parse_positive_int(value, false);
            } else if (arg == "--iterations") {
                iterations = parse_positive_int(value, false);
            } else if (arg == "--compute-iters") {
                compute_iters = parse_positive_int(value, false);
            } else if (arg == "--output") {
                output = value;
            } else {
                throw std::runtime_error("unknown argument: " + arg);
            }
        }

        if (ranks != 2) {
            throw std::runtime_error("mpi_overlap requires exactly two MPI ranks");
        }

        const char send_val = static_cast<char>('A' + rank);
        const char expected_val = static_cast<char>('A' + (1 - rank));
        std::vector<char> send_buf(static_cast<std::size_t>(kMessageSizes.back()), send_val);
        std::vector<char> recv_buf(static_cast<std::size_t>(kMessageSizes.back()), '\0');
        volatile double sink = 0.0;

        std::ofstream csv;
        if (rank == 0) {
            if (!output.parent_path().empty()) {
                std::filesystem::create_directories(output.parent_path());
            }
            csv.open(output);
            if (!csv) {
                throw std::runtime_error("cannot open output: " + output.string());
            }
            csv << "message_bytes,samples,iterations,compute_iters,"
                   "comm_only_ms,compute_only_ms,blocking_total_ms,"
                   "nonblocking_total_ms,blocking_overhead_ms,max_hideable_ms,"
                   "hidden_comm_ms,blocking_vs_nonblocking_ms,"
                   "overlap_efficiency_pct,exceeds_theoretical_limit\n"
                << std::setprecision(9);
        }

        for (const int bytes : kMessageSizes) {
            // Warm-up both communication and computation paths.
            MPI_Barrier(MPI_COMM_WORLD);
            for (int i = 0; i < warmup; ++i) {
                exchange_blocking(rank, send_buf, recv_buf, bytes);
                sink = independent_compute(compute_iters);
                exchange_nonblocking_with_compute(
                    rank, send_buf, recv_buf, bytes, compute_iters, sink
                );
            }

            std::vector<double> comm_samples;
            std::vector<double> comp_samples;
            std::vector<double> block_samples;
            std::vector<double> nonblock_samples;
            comm_samples.reserve(static_cast<std::size_t>(samples));
            comp_samples.reserve(static_cast<std::size_t>(samples));
            block_samples.reserve(static_cast<std::size_t>(samples));
            nonblock_samples.reserve(static_cast<std::size_t>(samples));

            // Interleave the four measurements per sample so VM scheduling
            // noise affects all modes symmetrically, then take medians.
            for (int s = 0; s < samples; ++s) {
                // 1. Communication-only baseline (blocking)
                std::fill(recv_buf.begin(), recv_buf.begin() + bytes, '\0');
                comm_samples.push_back(measure_sample_ms(iterations, [&]() {
                    exchange_blocking(rank, send_buf, recv_buf, bytes);
                }));
                verify_buffer(recv_buf, bytes, expected_val);

                // 2. Computation-only baseline
                comp_samples.push_back(measure_sample_ms(iterations, [&]() {
                    sink = independent_compute(compute_iters);
                }));

                // 3. Blocking communication + computation
                std::fill(recv_buf.begin(), recv_buf.begin() + bytes, '\0');
                block_samples.push_back(measure_sample_ms(iterations, [&]() {
                    exchange_blocking(rank, send_buf, recv_buf, bytes);
                    sink = independent_compute(compute_iters);
                }));
                verify_buffer(recv_buf, bytes, expected_val);

                // 4. Non-blocking MPI_Isend/MPI_Irecv overlapped with computation
                std::fill(recv_buf.begin(), recv_buf.begin() + bytes, '\0');
                nonblock_samples.push_back(measure_sample_ms(iterations, [&]() {
                    exchange_nonblocking_with_compute(
                        rank, send_buf, recv_buf, bytes, compute_iters, sink
                    );
                }));
                verify_buffer(recv_buf, bytes, expected_val);
            }

            if (rank == 0) {
                const double comm_only_ms = median_of(comm_samples);
                const double compute_only_ms = median_of(comp_samples);
                const double blocking_total_ms = median_of(block_samples);
                const double nonblocking_total_ms = median_of(nonblock_samples);

                const double blocking_overhead_ms =
                    blocking_total_ms - (comm_only_ms + compute_only_ms);
                const double max_hideable_ms =
                    std::min(comm_only_ms, compute_only_ms);
                const double hidden_comm_ms =
                    (comm_only_ms + compute_only_ms) - nonblocking_total_ms;
                const double blocking_vs_nonblocking_ms =
                    blocking_total_ms - nonblocking_total_ms;
                const double overlap_efficiency_pct =
                    (max_hideable_ms > 0.0)
                        ? (hidden_comm_ms / max_hideable_ms) * 100.0
                        : 0.0;
                const int exceeds_theoretical_limit =
                    (hidden_comm_ms > max_hideable_ms) ? 1 : 0;

                if (exceeds_theoretical_limit) {
                    std::cerr << "WARNING: bytes=" << bytes
                              << " hidden_comm_ms (" << hidden_comm_ms
                              << ") exceeds max_hideable_ms (" << max_hideable_ms
                              << ") — likely measurement/scheduling noise\n";
                }

                csv << bytes << ',' << samples << ',' << iterations << ','
                    << compute_iters << ',' << comm_only_ms << ','
                    << compute_only_ms << ',' << blocking_total_ms << ','
                    << nonblocking_total_ms << ',' << blocking_overhead_ms << ','
                    << max_hideable_ms << ',' << hidden_comm_ms << ','
                    << blocking_vs_nonblocking_ms << ','
                    << overlap_efficiency_pct << ','
                    << exceeds_theoretical_limit << '\n';
                csv.flush();
            }
        }

        MPI_Finalize();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "mpi_overlap rank " << rank << ": " << e.what() << '\n';
        MPI_Abort(MPI_COMM_WORLD, 1);
        return 1;
    }
}
