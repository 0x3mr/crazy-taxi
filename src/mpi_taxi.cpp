#include "analytics.hpp"

#include <mpi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::uint64_t kIoChunkBytes = 64ULL * 1024 * 1024;
constexpr int kPartitionTag = 100;

struct Options {
    std::filesystem::path input = "data/processed/taxi_2025_clean.csv";
    std::filesystem::path output = "results/mpi.csv";
    bool verbose = false;
};

void mpi_check(int code, std::string_view operation) {
    if (code == MPI_SUCCESS) {
        return;
    }

    char message[MPI_MAX_ERROR_STRING]{};
    int length = 0;
    MPI_Error_string(code, message, &length);

    throw std::runtime_error(
        std::string(operation) + ": " +
        std::string(message, static_cast<std::size_t>(length))
    );
}

Options parse_options(int argc, char** argv) {
    Options options;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];

        if (arg == "--verbose") {
            options.verbose = true;
            continue;
        }

        if (i + 1 >= argc) {
            throw std::runtime_error("Missing value for " + arg);
        }

        const std::string value = argv[++i];

        if (arg == "--input") {
            options.input = value;
        } else if (arg == "--output") {
            options.output = value;
        } else {
            throw std::runtime_error("Unknown option: " + arg);
        }
    }

    return options;
}

void read_exact_at(
    MPI_File file,
    std::uint64_t offset,
    char* buffer,
    int count
) {
    MPI_Status status{};

    mpi_check(
        MPI_File_read_at(
            file,
            static_cast<MPI_Offset>(offset),
            buffer,
            count,
            MPI_BYTE,
            &status
        ),
        "MPI_File_read_at"
    );

    int received = 0;
    mpi_check(
        MPI_Get_count(&status, MPI_BYTE, &received),
        "MPI_Get_count"
    );

    if (received != count) {
        throw std::runtime_error("Unexpected end of file while reading partition metadata");
    }
}

std::uint64_t find_header_end(MPI_File file, std::uint64_t file_size) {
    if (file_size == 0) {
        throw std::runtime_error("Input CSV is empty");
    }

    const int bytes_to_read = static_cast<int>(
        std::min<std::uint64_t>(file_size, 4096)
    );

    std::vector<char> buffer(static_cast<std::size_t>(bytes_to_read));

    read_exact_at(file, 0, buffer.data(), bytes_to_read);

    const auto newline = std::find(buffer.begin(), buffer.end(), '\n');

    if (newline == buffer.end()) {
        throw std::runtime_error("CSV header is missing or too long");
    }

    std::string header(buffer.begin(), newline);

    if (!header.empty() && header.back() == '\r') {
        header.pop_back();
    }

    if (header != taxi::kInputHeader) {
        throw std::runtime_error(
            std::string("Unexpected CSV header. Expected: ") +
            taxi::kInputHeader
        );
    }

    return static_cast<std::uint64_t>(
        std::distance(buffer.begin(), newline) + 1
    );
}

// Move an approximate partition boundary forward to the first
// complete record after it. This prevents splitting CSV records.
std::uint64_t align_boundary(
    MPI_File file,
    std::uint64_t nominal,
    std::uint64_t data_start,
    std::uint64_t file_size
) {
    if (nominal <= data_start || nominal >= file_size) {
        return nominal;
    }

    char previous = '\0';
    read_exact_at(file, nominal - 1, &previous, 1);

    if (previous == '\n') {
        return nominal;
    }

    constexpr int scan_size = 64 * 1024;
    std::vector<char> buffer(scan_size);

    std::uint64_t position = nominal;

    while (position < file_size) {
        const int amount = static_cast<int>(
            std::min<std::uint64_t>(
                scan_size,
                file_size - position
            )
        );

        read_exact_at(file, position, buffer.data(), amount);

        const auto newline = std::find(
            buffer.begin(),
            buffer.begin() + amount,
            '\n'
        );

        if (newline != buffer.begin() + amount) {
            return position + static_cast<std::uint64_t>(
                std::distance(buffer.begin(), newline)
            ) + 1;
        }

        position += static_cast<std::uint64_t>(amount);
    }

    return file_size;
}

std::array<std::uint64_t, 2> get_partition(
    MPI_File file,
    int rank,
    int process_count,
    std::uint64_t file_size,
    std::uint64_t header_end
) {
    std::array<std::uint64_t, 2> range{};

    if (rank == 0) {
        std::vector<std::uint64_t> boundaries(
            static_cast<std::size_t>(process_count) + 1
        );

        boundaries[0] = header_end;
        boundaries[process_count] = file_size;

        const std::uint64_t data_size = file_size - header_end;

        for (int r = 1; r < process_count; ++r) {
            const std::uint64_t nominal =
                header_end +
                (data_size * static_cast<std::uint64_t>(r)) /
                static_cast<std::uint64_t>(process_count);

            boundaries[r] = align_boundary(
                file,
                nominal,
                header_end,
                file_size
            );
        }

        for (int r = 1; r <= process_count; ++r) {
            if (boundaries[r] < boundaries[r - 1]) {
                throw std::runtime_error("Invalid or overlapping file partitions");
            }
        }

        range = {boundaries[0], boundaries[1]};

        // Point-to-point communication:
        // Rank 0 sends each worker its starting and ending byte offsets.
        for (int r = 1; r < process_count; ++r) {
            std::array<std::uint64_t, 2> worker_range{
                boundaries[r],
                boundaries[r + 1]
            };

            mpi_check(
                MPI_Send(
                    worker_range.data(),
                    2,
                    MPI_UINT64_T,
                    r,
                    kPartitionTag,
                    MPI_COMM_WORLD
                ),
                "MPI_Send partition"
            );
        }
    } else {
        mpi_check(
            MPI_Recv(
                range.data(),
                2,
                MPI_UINT64_T,
                0,
                kPartitionTag,
                MPI_COMM_WORLD,
                MPI_STATUS_IGNORE
            ),
            "MPI_Recv partition"
        );
    }

    return range;
}

std::string read_partition_collectively(
    MPI_File file,
    std::uint64_t start,
    std::uint64_t end
) {
    const std::uint64_t local_bytes = end - start;

    std::uint64_t maximum_bytes = 0;

    mpi_check(
        MPI_Allreduce(
            &local_bytes,
            &maximum_bytes,
            1,
            MPI_UINT64_T,
            MPI_MAX,
            MPI_COMM_WORLD
        ),
        "MPI_Allreduce partition sizes"
    );

    if (local_bytes > std::numeric_limits<std::size_t>::max()) {
        throw std::runtime_error("Partition is too large for local memory");
    }

    std::string data;

    int allocation_ok = 1;

    try {
        data.resize(static_cast<std::size_t>(local_bytes));
    } catch (const std::exception&) {
        allocation_ok = 0;
    }

    int all_allocations_ok = 0;

    mpi_check(
        MPI_Allreduce(
            &allocation_ok,
            &all_allocations_ok,
            1,
            MPI_INT,
            MPI_MIN,
            MPI_COMM_WORLD
        ),
        "MPI_Allreduce allocation status"
    );

    if (!all_allocations_ok) {
        throw std::runtime_error(
            "At least one process could not allocate its input partition"
        );
    }

    char dummy = '\0';

    // MPI_File_read_at_all is collective. Every rank must call it
    // the same number of times, even when its partition is smaller.
    for (std::uint64_t offset = 0; offset < maximum_bytes;
         offset += kIoChunkBytes) {

        const std::uint64_t remaining =
            offset < local_bytes ? local_bytes - offset : 0;

        const int count = static_cast<int>(
            std::min(kIoChunkBytes, remaining)
        );

        char* destination = count > 0
            ? data.data() + static_cast<std::size_t>(offset)
            : &dummy;

        const std::uint64_t safe_offset =
            std::min(offset, local_bytes);

        MPI_Status status{};

        mpi_check(
            MPI_File_read_at_all(
                file,
                static_cast<MPI_Offset>(start + safe_offset),
                destination,
                count,
                MPI_BYTE,
                &status
            ),
            "MPI_File_read_at_all"
        );

        int received = 0;

        mpi_check(
            MPI_Get_count(&status, MPI_BYTE, &received),
            "MPI_Get_count collective read"
        );

        if (received != count) {
            throw std::runtime_error(
                "Incomplete read of an assigned CSV partition"
            );
        }
    }

    return data;
}

int run_application(int argc, char** argv, int rank, int process_count, double init_ms) {
    const double app_start = MPI_Wtime();
    const Options options = parse_options(argc, argv);

    const double open_partition_start = MPI_Wtime();
    MPI_File file = MPI_FILE_NULL;

    mpi_check(
        MPI_File_open(
            MPI_COMM_WORLD,
            options.input.string().c_str(),
            MPI_MODE_RDONLY,
            MPI_INFO_NULL,
            &file
        ),
        "MPI_File_open"
    );

    mpi_check(
        MPI_File_set_errhandler(file, MPI_ERRORS_RETURN),
        "MPI_File_set_errhandler"
    );

    MPI_Offset raw_file_size = 0;

    mpi_check(
        MPI_File_get_size(file, &raw_file_size),
        "MPI_File_get_size"
    );

    if (raw_file_size <= 0) {
        throw std::runtime_error("Input file is empty or has an invalid size");
    }

    const auto file_size = static_cast<std::uint64_t>(raw_file_size);

    std::uint64_t header_end = 0;

    if (rank == 0) {
        header_end = find_header_end(file, file_size);
    }

    std::array<std::uint64_t, 2> range =
        get_partition(
            file,
            rank,
            process_count,
            file_size,
            header_end
        );

    const std::uint64_t local_bytes = range[1] - range[0];
    const double open_partition_ms = (MPI_Wtime() - open_partition_start) * 1000.0;

    if (options.verbose) {
        std::cerr
            << "rank=" << rank
            << " start=" << range[0]
            << " end=" << range[1]
            << " bytes=" << local_bytes
            << '\n';
    }

    mpi_check(
        MPI_Barrier(MPI_COMM_WORLD),
        "MPI_Barrier before processing"
    );

    // 1. Read the assigned byte range.
    const double read_start = MPI_Wtime();

    std::string local_data = read_partition_collectively(
        file,
        range[0],
        range[1]
    );

    mpi_check(
        MPI_File_close(&file),
        "MPI_File_close"
    );

    const double read_ms = (MPI_Wtime() - read_start) * 1000.0;

    // 2. Parse only this process's complete records.
    std::vector<taxi::Trip> local_trips;

    int parse_ok = 1;
    std::string parse_error;

    const double parse_start = MPI_Wtime();

    try {
        local_trips.reserve(local_data.size() / 20 + 1);
        taxi::parse_range(local_data, local_trips, 2);
    } catch (const std::exception& e) {
        parse_ok = 0;
        parse_error = e.what();
    }

    const double parse_ms = (MPI_Wtime() - parse_start) * 1000.0;

    int all_parse_ok = 0;

    mpi_check(
        MPI_Allreduce(
            &parse_ok,
            &all_parse_ok,
            1,
            MPI_INT,
            MPI_MIN,
            MPI_COMM_WORLD
        ),
        "MPI_Allreduce parsing status"
    );

    if (!all_parse_ok) {
        if (!parse_ok) {
            std::cerr
                << "Rank " << rank
                << " parsing error (partition-local line): " << parse_error
                << '\n';
        }

        throw std::runtime_error("At least one process failed to parse its partition");
    }

    const std::uint64_t local_records =
        static_cast<std::uint64_t>(local_trips.size());

    // 3. Determine one common zone range for all processes.
    const double zone_range_start = MPI_Wtime();

    int local_min_zone = std::numeric_limits<int>::max();
    int local_max_zone = std::numeric_limits<int>::min();

    for (const auto& trip : local_trips) {
        local_min_zone = std::min(local_min_zone, trip.pickup_zone);
        local_max_zone = std::max(local_max_zone, trip.pickup_zone);
    }

    int global_min_zone = 0;
    int global_max_zone = 0;

    mpi_check(
        MPI_Allreduce(
            &local_min_zone,
            &global_min_zone,
            1,
            MPI_INT,
            MPI_MIN,
            MPI_COMM_WORLD
        ),
        "MPI_Allreduce minimum zone"
    );

    mpi_check(
        MPI_Allreduce(
            &local_max_zone,
            &global_max_zone,
            1,
            MPI_INT,
            MPI_MAX,
            MPI_COMM_WORLD
        ),
        "MPI_Allreduce maximum zone"
    );

    const double zone_range_ms = (MPI_Wtime() - zone_range_start) * 1000.0;

    double aggregation_ms = 0.0;
    double reduction_ms = 0.0;
    double writing_ms = 0.0;
    std::uint64_t global_records = 0;
    std::size_t group_count = 0;

    if (global_min_zone == std::numeric_limits<int>::max()) {
        if (rank == 0) {
            const double writing_start = MPI_Wtime();
            taxi::write_results(options.output, taxi::Results{});
            writing_ms = (MPI_Wtime() - writing_start) * 1000.0;
        }
        global_min_zone = 0;
        global_max_zone = 0;
    } else {
        const std::int64_t zone_count =
            static_cast<std::int64_t>(global_max_zone) -
            static_cast<std::int64_t>(global_min_zone) + 1;

        if (zone_count <= 0) {
            throw std::runtime_error("Invalid pickup zone range");
        }

        const std::uint64_t bin_count =
            static_cast<std::uint64_t>(zone_count) * taxi::kHours;

        if (bin_count > taxi::kMaxDenseBins ||
            bin_count > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
            throw std::runtime_error(
                "Pickup zone range is too large for the dense MPI aggregation table"
            );
        }

        const int mpi_bin_count = static_cast<int>(bin_count);

        // 4. Aggregate locally using the same DenseTable as Phase 1.
        const double aggregation_start = MPI_Wtime();

        taxi::DenseTable local_table(global_min_zone, global_max_zone);

        for (const auto& trip : local_trips) {
            local_table.add(trip);
        }

        aggregation_ms = (MPI_Wtime() - aggregation_start) * 1000.0;

        // 5. Combine all local statistics.
        const double reduction_start = MPI_Wtime();

        std::vector<std::uint64_t> global_counts;
        std::vector<double> global_sums;

        if (rank == 0) {
            global_counts.resize(static_cast<std::size_t>(bin_count));
            global_sums.resize(static_cast<std::size_t>(bin_count));
        }

        std::uint64_t dummy_count = 0;
        double dummy_sum = 0.0;

        mpi_check(
            MPI_Reduce(
                local_table.counts.data(),
                rank == 0 ? global_counts.data() : &dummy_count,
                mpi_bin_count,
                MPI_UINT64_T,
                MPI_SUM,
                0,
                MPI_COMM_WORLD
            ),
            "MPI_Reduce trip counts"
        );

        mpi_check(
            MPI_Reduce(
                local_table.sums.data(),
                rank == 0 ? global_sums.data() : &dummy_sum,
                mpi_bin_count,
                MPI_DOUBLE,
                MPI_SUM,
                0,
                MPI_COMM_WORLD
            ),
            "MPI_Reduce distance sums"
        );

        mpi_check(
            MPI_Reduce(
                &local_records,
                &global_records,
                1,
                MPI_UINT64_T,
                MPI_SUM,
                0,
                MPI_COMM_WORLD
            ),
            "MPI_Reduce total records"
        );

        reduction_ms = (MPI_Wtime() - reduction_start) * 1000.0;

        // 6. Only rank 0 writes the combined results.
        if (rank == 0) {
            const double writing_start = MPI_Wtime();

            taxi::Results results;

            for (int zone = global_min_zone; zone <= global_max_zone; ++zone) {
                for (int hour = 0; hour < taxi::kHours; ++hour) {
                    const std::size_t index =
                        static_cast<std::size_t>(zone - global_min_zone) *
                        taxi::kHours +
                        static_cast<std::size_t>(hour);

                    if (global_counts[index] == 0) {
                        continue;
                    }

                    results.emplace(
                        taxi::Key{zone, hour},
                        taxi::Aggregate{
                            global_counts[index],
                            global_sums[index]
                        }
                    );
                }
            }

            const std::uint64_t counted_records = std::accumulate(
                global_counts.begin(),
                global_counts.end(),
                std::uint64_t{0}
            );

            if (counted_records != global_records) {
                throw std::runtime_error(
                    "Record count mismatch after MPI reduction"
                );
            }

            taxi::write_results(options.output, results);

            group_count = results.size();

            writing_ms = (MPI_Wtime() - writing_start) * 1000.0;
        }
    }

    const double end_to_end_ms =
        (MPI_Wtime() - app_start) * 1000.0 + init_ms;

    // Report the slowest rank's timing for each stage.
    const std::array<double, 9> local_times{
        init_ms,
        open_partition_ms,
        read_ms,
        parse_ms,
        zone_range_ms,
        aggregation_ms,
        reduction_ms,
        writing_ms,
        end_to_end_ms
    };

    std::array<double, 9> maximum_times{};

    mpi_check(
        MPI_Reduce(
            local_times.data(),
            rank == 0 ? maximum_times.data() : nullptr,
            static_cast<int>(local_times.size()),
            MPI_DOUBLE,
            MPI_MAX,
            0,
            MPI_COMM_WORLD
        ),
        "MPI_Reduce timing results"
    );

    if (rank == 0) {
        std::cout << "\n========== MPI TAXI RESULTS ==========\n";
        std::cout << "processes=" << process_count << '\n';
        std::cout << "file_bytes=" << file_size << '\n';
        std::cout << "records=" << global_records << '\n';
        std::cout << "groups=" << group_count << '\n';
        std::cout << "min_zone=" << global_min_zone << '\n';
        std::cout << "max_zone=" << global_max_zone << '\n';

        std::cout << "init_ms=" << maximum_times[0] << '\n';
        std::cout << "open_partition_ms=" << maximum_times[1] << '\n';
        std::cout << "read_ms=" << maximum_times[2] << '\n';
        std::cout << "parse_ms=" << maximum_times[3] << '\n';
        std::cout << "zone_range_ms=" << maximum_times[4] << '\n';
        std::cout << "aggregation_ms=" << maximum_times[5] << '\n';
        std::cout << "reduction_ms=" << maximum_times[6] << '\n';
        std::cout << "writing_ms=" << maximum_times[7] << '\n';
        std::cout << "end_to_end_ms=" << maximum_times[8] << '\n';

        std::cout << "output=" << options.output.string() << '\n';
    }

    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const auto init_start = std::chrono::steady_clock::now();
    const int init_status = MPI_Init(&argc, &argv);
    const double init_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - init_start
    ).count();

    if (init_status != MPI_SUCCESS) {
        std::cerr << "Could not initialize MPI\n";
        return 1;
    }

    int rank = 0;
    int process_count = 0;

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &process_count);
    MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN);

    int exit_code = 0;

    try {
        exit_code = run_application(
            argc,
            argv,
            rank,
            process_count,
            init_ms
        );
    } catch (const std::exception& e) {
        std::cerr
            << "Rank " << rank
            << " failed: " << e.what()
            << '\n';

        MPI_Abort(MPI_COMM_WORLD, 2);
        return 2;
    }

    const int finalize_status = MPI_Finalize();

    if (finalize_status != MPI_SUCCESS) {
        std::cerr << "MPI_Finalize failed\n";
        return 2;
    }

    return exit_code;
}
