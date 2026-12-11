#include <mpi.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr std::array<int, 13> sizes{1, 8, 64, 256, 1024, 4096, 16384,
    65536, 101760, 131072, 262144, 1048576, 4194304};

int count(const std::string& value, bool allow_zero) {
    std::size_t consumed = 0;
    const long n = std::stol(value, &consumed);
    if (consumed != value.size() || n < (allow_zero ? 0 : 1) ||
        n > std::numeric_limits<int>::max()) {
        throw std::runtime_error("invalid exchange count: " + value);
    }
    return static_cast<int>(n);
}

void exchange(int rank, std::vector<char>& buffer, int bytes, int iterations) {
    for (int i = 0; i < iterations; ++i) {
        if (rank == 0) {
            MPI_Send(buffer.data(), bytes, MPI_BYTE, 1, 0, MPI_COMM_WORLD);
            MPI_Recv(buffer.data(), bytes, MPI_BYTE, 1, 1, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
        } else {
            MPI_Recv(buffer.data(), bytes, MPI_BYTE, 0, 0, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
            MPI_Send(buffer.data(), bytes, MPI_BYTE, 0, 1, MPI_COMM_WORLD);
        }
    }
}
}

int main(int argc, char** argv) {
    if (MPI_Init(&argc, &argv) != MPI_SUCCESS) return 1;
    int rank = 0, ranks = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &ranks);
    try {
        int warmup = 100, iterations = 1000;
        std::filesystem::path output = "results/phase2/pingpong.csv";
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--help") {
                if (rank == 0) std::cout << "mpi_pingpong [--warmup N] [--iterations N] [--output PATH]\n";
                MPI_Finalize();
                return 0;
            }
            if (i + 1 == argc) throw std::runtime_error("missing value for " + arg);
            const std::string value = argv[++i];
            if (arg == "--warmup") warmup = count(value, true);
            else if (arg == "--iterations") iterations = count(value, false);
            else if (arg == "--output") output = value;
            else throw std::runtime_error("unknown argument: " + arg);
        }
        if (ranks != 2) throw std::runtime_error("mpi_pingpong requires exactly two MPI ranks");

        std::vector<char> buffer(sizes.back(), 'x');
        std::ofstream csv;
        if (rank == 0) {
            if (!output.parent_path().empty()) std::filesystem::create_directories(output.parent_path());
            csv.open(output);
            if (!csv) throw std::runtime_error("cannot open output: " + output.string());
            csv << "message_bytes,iterations,rtt_us,one_way_latency_us,bandwidth_mb_s\n"
                << std::setprecision(12);
        }
        for (const int bytes : sizes) {
            MPI_Barrier(MPI_COMM_WORLD);
            exchange(rank, buffer, bytes, warmup);
            MPI_Barrier(MPI_COMM_WORLD);
            const double start = MPI_Wtime();
            exchange(rank, buffer, bytes, iterations);
            const double elapsed = MPI_Wtime() - start;
            if (rank == 0) {
                if (elapsed <= 0.0) throw std::runtime_error("nonpositive measured duration");
                const double rtt = elapsed / iterations;
                csv << bytes << ',' << iterations << ',' << rtt * 1e6 << ','
                    << rtt * 0.5e6 << ',' << 2.0 * bytes / rtt / 1e6 << '\n';
                csv.flush();
                if (!csv) throw std::runtime_error("cannot write ping-pong CSV");
            }
        }
        MPI_Finalize();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "mpi_pingpong rank " << rank << ": " << e.what() << '\n';
        MPI_Abort(MPI_COMM_WORLD, 1);
        return 1;
    }
}
