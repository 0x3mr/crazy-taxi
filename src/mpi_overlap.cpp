#include <mpi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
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

void run_blocking_step(
    int rank,
    const std::vector<char>& send_buf,
    std::vector<char>& recv_buf,
    int bytes,
    int compute_iters,
    volatile double& sink
) {
    const int peer = 1 - rank;
    if (rank == 0) {
        MPI_Send(send_buf.data(), bytes, MPI_BYTE, peer, 0, MPI_COMM_WORLD);
        MPI_Recv(recv_buf.data(), bytes, MPI_BYTE, peer, 1, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
    } else {
        MPI_Recv(recv_buf.data(), bytes, MPI_BYTE, peer, 0, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
        MPI_Send(send_buf.data(), bytes, MPI_BYTE, peer, 1, MPI_COMM_WORLD);
    }
    sink = independent_compute(compute_iters);
}

void run_nonblocking_step(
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
        int iterations = 200;
        int compute_iters = 500000;
        std::filesystem::path output = "results/phase2/overlap.csv";

        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--help") {
                if (rank == 0) {
                    std::cout << "mpi_overlap [--warmup N] [--iterations N] "
                                 "[--compute-iters N] [--output PATH]\n";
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
            csv << "message_bytes,iterations,compute_iters,comm_only_ms,"
                   "compute_only_ms,blocking_total_ms,nonblocking_total_ms,"
                   "hidden_comm_ms,overlap_efficiency_pct\n"
                << std::setprecision(9);
        }

        for (const int bytes : kMessageSizes) {
            // Warm-up both paths
            MPI_Barrier(MPI_COMM_WORLD);
            for (int i = 0; i < warmup; ++i) {
                run_blocking_step(rank, send_buf, recv_buf, bytes, compute_iters, sink);
                run_nonblocking_step(rank, send_buf, recv_buf, bytes, compute_iters, sink);
            }

            // 1. Communication-only baseline (blocking)
            MPI_Barrier(MPI_COMM_WORLD);
            const double comm_start = MPI_Wtime();
            for (int i = 0; i < iterations; ++i) {
                run_blocking_step(rank, send_buf, recv_buf, bytes, 0, sink);
            }
            const double comm_only_ms =
                (MPI_Wtime() - comm_start) * 1000.0 / static_cast<double>(iterations);

            // 2. Computation-only baseline
            MPI_Barrier(MPI_COMM_WORLD);
            const double comp_start = MPI_Wtime();
            for (int i = 0; i < iterations; ++i) {
                sink = independent_compute(compute_iters);
            }
            const double compute_only_ms =
                (MPI_Wtime() - comp_start) * 1000.0 / static_cast<double>(iterations);

            // 3. Blocking communication + computation
            std::fill(recv_buf.begin(), recv_buf.begin() + bytes, '\0');
            MPI_Barrier(MPI_COMM_WORLD);
            const double block_start = MPI_Wtime();
            for (int i = 0; i < iterations; ++i) {
                run_blocking_step(rank, send_buf, recv_buf, bytes, compute_iters, sink);
            }
            const double blocking_total_ms =
                (MPI_Wtime() - block_start) * 1000.0 / static_cast<double>(iterations);
            verify_buffer(recv_buf, bytes, expected_val);

            // 4. Non-blocking MPI_Isend/MPI_Irecv overlapped with computation
            std::fill(recv_buf.begin(), recv_buf.begin() + bytes, '\0');
            MPI_Barrier(MPI_COMM_WORLD);
            const double nonblock_start = MPI_Wtime();
            for (int i = 0; i < iterations; ++i) {
                run_nonblocking_step(rank, send_buf, recv_buf, bytes, compute_iters, sink);
            }
            const double nonblocking_total_ms =
                (MPI_Wtime() - nonblock_start) * 1000.0 / static_cast<double>(iterations);
            verify_buffer(recv_buf, bytes, expected_val);

            const double local_times[4]{
                comm_only_ms, compute_only_ms, blocking_total_ms, nonblocking_total_ms
            };
            double max_times[4]{};
            MPI_Reduce(local_times, max_times, 4, MPI_DOUBLE, MPI_MAX, 0, MPI_COMM_WORLD);

            if (rank == 0) {
                const double hidden_ms = max_times[2] - max_times[3];
                const double overlap_pct =
                    (max_times[0] > 0.0) ? (hidden_ms / max_times[0]) * 100.0 : 0.0;
                csv << bytes << ',' << iterations << ',' << compute_iters << ','
                    << max_times[0] << ',' << max_times[1] << ','
                    << max_times[2] << ',' << max_times[3] << ','
                    << hidden_ms << ',' << overlap_pct << '\n';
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
