#!/usr/bin/env python3

import argparse
import csv
import math
import subprocess
import tempfile
from pathlib import Path


HEADER = "pickup_zone_id,hour_of_day,trip_distance"


def run(command, description):
    print(f"\nRunning: {description}")

    result = subprocess.run(
        command,
        capture_output=True,
        text=True,
        timeout=90
    )

    if result.returncode != 0:
        print(result.stdout)
        print(result.stderr)
        raise RuntimeError(f"{description} failed")

    if result.stdout:
        print(result.stdout)

    return result


def create_input(path, rows, final_newline=True):
    content = HEADER + "\n"

    content += "\n".join(
        f"{zone},{hour},{distance:.10f}"
        for zone, hour, distance in rows
    )

    if final_newline:
        content += "\n"

    path.write_text(content, encoding="utf-8")


def read_results(path):
    results = {}

    with path.open(newline="", encoding="utf-8") as file:
        reader = csv.DictReader(file)

        required = {
            "pickup_zone_id",
            "hour_of_day",
            "trip_count",
            "total_distance",
            "average_distance"
        }

        if not required.issubset(reader.fieldnames or []):
            raise AssertionError(f"Unexpected output header: {reader.fieldnames}")

        for row in reader:
            key = (
                int(row["pickup_zone_id"]),
                int(row["hour_of_day"])
            )

            if key in results:
                raise AssertionError(f"Duplicate result group: {key}")

            results[key] = {
                "count": int(row["trip_count"]),
                "total": float(row["total_distance"]),
                "average": float(row["average_distance"])
            }

    return results


def compare_results(reference, candidate):
    expected = read_results(reference)
    actual = read_results(candidate)

    if expected.keys() != actual.keys():
        raise AssertionError("The result groups do not match")

    for key, expected_value in expected.items():
        actual_value = actual[key]

        if expected_value["count"] != actual_value["count"]:
            raise AssertionError(f"Trip count mismatch for {key}")

        for field in ("total", "average"):
            if not math.isclose(
                expected_value[field],
                actual_value[field],
                rel_tol=1e-9,
                abs_tol=1e-8
            ):
                raise AssertionError(
                    f"{field} mismatch for {key}: "
                    f"{expected_value[field]} != {actual_value[field]}"
                )

    print(
        f"PASS: {len(expected)} groups match "
        f"across {sum(v['count'] for v in expected.values())} trips"
    )


def run_mpi(
    args,
    input_path,
    output_path,
    process_count,
    oversubscribe
):
    command = [args.mpiexec]

    if oversubscribe:
        command.append("--oversubscribe")

    command.extend([
        args.numproc_flag,
        str(process_count),
        args.mpi,
        "--input",
        str(input_path),
        "--output",
        str(output_path)
    ])

    run(command, f"MPI with {process_count} processes")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mpi", required=True)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--openmp", default=None)
    parser.add_argument("--mpiexec", required=True)
    parser.add_argument("--numproc-flag", default="-n")
    args = parser.parse_args()

    for executable in (args.mpi, args.serial, args.mpiexec):
        if not Path(executable).exists():
            raise SystemExit(f"Required executable not found: {executable}")

    version = subprocess.run(
        [args.mpiexec, "--version"],
        capture_output=True,
        text=True
    )

    version_text = version.stdout + version.stderr
    oversubscribe = "Open MPI" in version_text

    with tempfile.TemporaryDirectory(prefix="crazy-taxi-mpi-") as temp:
        workdir = Path(temp)

        # Test uneven partitions across 1, 2, and 4 processes.
        uneven_input = workdir / "uneven.csv"

        rows = [
            (
                [1, 4, 161, 237, 265][i % 5],
                (i * 7) % 24,
                ((i % 97) + 1) / 10.0
            )
            for i in range(257)
        ]

        create_input(uneven_input, rows)

        serial_output = workdir / "serial.csv"

        run([
            args.serial,
            "--input", str(uneven_input),
            "--output", str(serial_output)
        ], "Sequential reference for uneven dataset")

        for processes in (1, 2, 4, 8):
            mpi_output = workdir / f"mpi_{processes}.csv"

            run_mpi(
                args,
                uneven_input,
                mpi_output,
                processes,
                oversubscribe
            )

            compare_results(serial_output, mpi_output)

        if args.openmp and Path(args.openmp).exists():
            openmp_output = workdir / "openmp.csv"
            run([
                args.openmp,
                "--input", str(uneven_input),
                "--output", str(openmp_output),
                "--threads", "4"
            ], "OpenMP reference for uneven dataset")
            compare_results(openmp_output, workdir / "mpi_4.csv")

        # Test header-only (0 data rows) CSV.
        empty_input = workdir / "empty.csv"
        create_input(empty_input, [])
        empty_serial = workdir / "empty_serial.csv"
        empty_mpi = workdir / "empty_mpi.csv"
        run([
            args.serial,
            "--input", str(empty_input),
            "--output", str(empty_serial)
        ], "Sequential reference for empty dataset")
        run_mpi(args, empty_input, empty_mpi, 2, oversubscribe)
        compare_results(empty_serial, empty_mpi)

        # Test malformed CSV input fails cleanly with non-zero exit code.
        bad_input = workdir / "bad.csv"
        bad_input.write_text(HEADER + "\n1,2,not_a_number\n", encoding="utf-8")
        bad_cmd = [args.mpiexec]
        if oversubscribe:
            bad_cmd.append("--oversubscribe")
        bad_cmd.extend([
            args.numproc_flag, "2",
            args.mpi, "--input", str(bad_input),
            "--output", str(workdir / "bad_out.csv")
        ])
        bad_res = subprocess.run(bad_cmd, capture_output=True, text=True, timeout=30)
        if bad_res.returncode == 0:
            raise AssertionError("Malformed CSV unexpectedly succeeded under MPI")
        print("PASS: malformed CSV rejected with non-zero exit code")

        # Test fewer records than MPI processes.
        # This exercises ranks with empty partitions.
        tiny_input = workdir / "tiny.csv"

        tiny_rows = [
            (161, 8, 3.45),
            (237, 9, 5.20),
            (265, 14, 7.80)
        ]

        create_input(
            tiny_input,
            tiny_rows,
            final_newline=False
        )

        tiny_serial = workdir / "tiny_serial.csv"

        run([
            args.serial,
            "--input", str(tiny_input),
            "--output", str(tiny_serial)
        ], "Sequential reference for tiny dataset")

        tiny_mpi = workdir / "tiny_mpi.csv"

        run_mpi(
            args,
            tiny_input,
            tiny_mpi,
            4,
            oversubscribe
        )

        compare_results(tiny_serial, tiny_mpi)

    print("\nAll automated MPI tests passed.")


if __name__ == "__main__":
    main()
