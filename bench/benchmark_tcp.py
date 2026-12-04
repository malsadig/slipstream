import argparse
import csv
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import tempfile
import time

from collections import Counter
from contextlib import ExitStack
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ORDER_REQUESTS = 5_000
LAST_ORDER_REQUEST_MS = 500 + (ORDER_REQUESTS - 1) * 2
END_MS = LAST_ORDER_REQUEST_MS + 500


def timestamp(ms):
    seconds, milliseconds = divmod(ms, 1000)
    minutes, seconds = divmod(seconds, 60)
    hours, minutes = divmod(minutes, 60)
    return f"{hours:02d}:{minutes:02d}:{seconds:02d}.{milliseconds:03d}"


def write_workload(path):
    rows = []

    def market_data(ms, symbol="SYNTH1"):
        rows.append((
            ms,
            ["Q", symbol, "100", "100000", "100", "100000", "", "", ""],
        ))

    for ms in range(0, 201, 20):
        market_data(ms)
    for ms in range(300, LAST_ORDER_REQUEST_MS + 1, 100):
        market_data(ms)

    # The replay adapter converts historical-schema T rows into order requests.
    for i in range(ORDER_REQUESTS):
        side = "B" if i % 4 < 2 else "S"
        qty = "100" if i % 2 == 0 else "101"
        rows.append((
            500 + i * 2,
            ["T", "SYNTH1", "", "", "", "", "100", qty, side],
        ))

    # Quiet tail before the existing first-EOF shutdown.
    market_data(END_MS, "OTHER")
    rows.sort(key=lambda row: row[0])

    with path.open("w", newline="") as file:
        writer = csv.writer(file, lineterminator="\n")
        writer.writerow([
            "Timestamp", "Type", "Symbol",
            "BidPrice", "BidQty", "AskPrice", "AskQty",
            "Price", "Qty", "Aggressor",
        ])
        for ms, fields in rows:
            writer.writerow([timestamp(ms), *fields])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--build-dir", type=Path, default=ROOT / "build-release"
    )
    parser.add_argument(
        "--output-root", type=Path, default=ROOT / "tmp"
    )
    parser.add_argument("--md-port", type=int, default=14200)
    parser.add_argument("--oe-port", type=int, default=14300)

    parser.add_argument(
        "--transport", choices=("tcp", "udp-multicast"), default="tcp"
    )
    parser.add_argument("--md-group", default="239.255.0.1")
    parser.add_argument("--md-interface", default="127.0.0.1")
    parser.add_argument("--profile", action="store_true")
    for role in ("feed", "reporter", "md", "oe", "harness"):
        parser.add_argument(f"--{role}-cpu", type=int)

    args = parser.parse_args()

    requested_cpus = {
        role: getattr(args, f"{role}_cpu")
        for role in ("feed", "reporter", "md", "oe", "harness")
    }
    affinity_enabled = any(
        cpu is not None for cpu in requested_cpus.values()
    )
    allowed_cpus = os.sched_getaffinity(0)
    for role, cpu in requested_cpus.items():
        if cpu is not None and cpu not in allowed_cpus:
            parser.error(
                f"--{role}-cpu must be one of {sorted(allowed_cpus)}"
            )

    affinity = {
        "allowed_cpus": sorted(allowed_cpus),
        "requested": requested_cpus,
        "threads": {},
    }

    def configure_affinity(role, tid):
        before = os.sched_getaffinity(tid)
        cpu = requested_cpus[role]
        if cpu is not None:
            os.sched_setaffinity(tid, {cpu})
        effective = os.sched_getaffinity(tid)
        if cpu is not None and effective != {cpu}:
            raise RuntimeError(
                f"{role}: expected CPU {cpu}, got {sorted(effective)}"
            )
        affinity["threads"][role] = {
            "tid": tid,
            "before": sorted(before),
            "effective": sorted(effective),
        }

    if args.harness_cpu is not None:
        configure_affinity("harness", os.getpid())

    if args.profile and shutil.which("perf") is None:
        parser.error("--profile requires perf")

    udp = args.transport == "udp-multicast"
    md_host = args.md_group if udp else "127.0.0.1"
    ready_marker = (
        "MD multicast ready; waiting for OE"
        if udp else "Waiting for both clients"
    )

    if not (
        0 < args.md_port <= 65535
        and 0 < args.oe_port <= 65535
        and args.md_port != args.oe_port
    ):
        parser.error("Use distinct ports from 1 to 65535")

    build = args.build_dir.resolve()
    binaries = ("slipstream", "md_client", "oe_client")
    for name in binaries:
        if not (build / name).is_file():
            raise RuntimeError(f"Missing executable: {build / name}")

    cache = (build / "CMakeCache.txt").read_text()
    if "CMAKE_BUILD_TYPE:STRING=Release" not in cache.splitlines():
        raise RuntimeError("Use a Release build for this benchmark")

    output_root = args.output_root.resolve()
    output_root.mkdir(parents=True, exist_ok=True)

    prefix = "profile" if args.profile else "bench"
    run = Path(tempfile.mkdtemp(
        prefix=f"{prefix}-{args.transport}-",
        dir=output_root,
    ))

    print(f"Results directory: {run}", flush=True)

    input_csv = run / "input.csv"
    write_workload(input_csv)
    shutil.copyfile(build / "CMakeCache.txt", run / "CMakeCache.txt")

    commands = {
        "server": [
            str(build / "slipstream"),
            "--symbol", "SYNTH1",
            "--vwap-window-ms", "100",
            "--max-quantity", "100",
            "--band-bps", "0",
            "--participation-cap", "1",
            "--md-host", md_host,
            "--md-port", str(args.md_port),
            "--oe-host", "127.0.0.1",
            "--oe-port", str(args.oe_port),
            "--transport", args.transport,
            "--latency-capacity", str(ORDER_REQUESTS),
        ],
    }

    if udp:
        commands["server"] += ["--md-interface", args.md_interface]

    children = {}
    with ExitStack() as files:
        def launch(name):
            stdout = files.enter_context(
                (run / f"{name}.stdout.log").open("w")
            )
            stderr = files.enter_context(
                (run / f"{name}.stderr.log").open("w")
            )
            child = subprocess.Popen(
                commands[name],
                cwd=ROOT,
                stdin=subprocess.DEVNULL,
                stdout=stdout,
                stderr=stderr,
            )
            children[name] = child
            if affinity_enabled and name in ("md", "oe"):
                configure_affinity(name, child.pid)
            return child

        try:
            server = launch("server")
            ready_deadline = time.monotonic() + 5

            while ready_marker not in (
                run / "server.stderr.log"
            ).read_text():
                if server.poll() is not None:
                    raise RuntimeError("Server exited; inspect its stderr log")
                if time.monotonic() >= ready_deadline:
                    raise RuntimeError("Server readiness timeout")
                time.sleep(0.01)

            if affinity_enabled:
                tids = {
                    int(path.name)
                    for path in Path(f"/proc/{server.pid}/task").iterdir()
                }
                other_tids = tids - {server.pid}
                if server.pid not in tids or len(other_tids) != 1:
                    raise RuntimeError(
                        f"Expected feed and reporter threads; found {sorted(tids)}"
                    )
                configure_affinity("feed", server.pid)
                configure_affinity("reporter", other_tids.pop())

            if args.profile:
                commands["perf"] = [
                    "perf", "record",
                    "-e", "cpu-clock:u",
                    "-F", "9999",
                    "--call-graph", "dwarf,8192",
                    "--user-callchains",
                    "-o", str(run / "perf.data"),
                    "-p", str(server.pid),
                ]
                launch("perf")

            start_ns = str(time.time_ns() + 1_000_000_000)

            commands["md"] = [
                str(build / "md_client"),
                str(input_csv),
                "--udp-multicast" if udp else "--tcp",
                md_host,
                str(args.md_port),
            ]

            if udp:
                commands["md"] += ["--interface", args.md_interface]

            commands["md"] += ["--start-at-ns", start_ns]

            commands["oe"] = [
                str(build / "oe_client"),
                str(input_csv),
                "--tcp", "127.0.0.1", str(args.oe_port),
                "--start-at-ns", start_ns,
            ]

            launch("md")
            launch("oe")

            if affinity_enabled and time.time_ns() >= int(start_ns):
                raise RuntimeError(
                    "Affinity setup finished after replay start; discard this run"
                )

            deadline = time.monotonic() + 1 + END_MS / 1000 + 5
            exit_codes = {
                name: child.wait(
                    timeout=max(0.1, deadline - time.monotonic())
                )
                for name, child in children.items()
            }
        finally:
            for child in children.values():
                if child.poll() is None:
                    child.kill()
            for child in children.values():
                child.wait()

    if any(code != 0 for code in exit_codes.values()):
        raise RuntimeError(f"Child failed: {exit_codes}; inspect logs")

    report = (run / "server.stdout.log").read_text()

    selected_market_data_updates = len(re.findall(
        r"^ts_ns=\d+ symbol=SYNTH1 ",
        report,
        re.MULTILINE,
    ))

    if selected_market_data_updates != 113:
        raise RuntimeError(
            f"Incomplete MD workload: {selected_market_data_updates}/113 selected market-data updates"
        )

    responses = (run / "oe.stdout.log").read_text()
    statuses = Counter(re.findall(
        r"^\[ORDER_RESPONSE\].* status=([AR]) ", responses, re.MULTILINE
    ))

    count_match = re.search(
        r"^order-request-to-response samples\s+(\d+)$", report, re.MULTILINE
    )
    if count_match is None:
        raise RuntimeError("Missing latency sample count")
    samples = int(count_match.group(1))

    if samples != ORDER_REQUESTS or statuses != Counter(A=2500, R=2500):
        raise RuntimeError(
            f"Incomplete/unexpected run: samples={samples}, "
            f"statuses={dict(statuses)}"
        )

    percentiles = {}
    for label in ("p50", "p99", "p99.9"):
        match = re.search(
            rf"^order-request-to-response {re.escape(label)}\s+(\d+\.\d+) us$",
            report,
            re.MULTILINE,
        )
        if match is None:
            raise RuntimeError(f"Missing percentile: {label}")
        percentiles[label] = float(match.group(1))

    if not (
        0 <= percentiles["p50"]
        <= percentiles["p99"]
        <= percentiles["p99.9"]
    ):
        raise RuntimeError("Invalid percentile ordering")

    def git(*arguments):
        return subprocess.check_output(
            ["git", "-C", str(ROOT), *arguments], text=True
        ).strip()

    compiler = re.search(
        r"^CMAKE_CXX_COMPILER:[^=]+=(.+)$", cache, re.MULTILINE
    ).group(1)

    cpu_model = next(
        (
            line.split(":", 1)[1].strip()
            for line in Path("/proc/cpuinfo").read_text().splitlines()
            if line.startswith("model name")
        ),
        platform.machine(),
    )

    summary = {
        "transport": args.transport,
        "oe_transport": "tcp",
        "selected_market_data_reports": selected_market_data_updates,
        "workload": {
            "type": "synthetic paced replay",
            "order_requests": ORDER_REQUESTS,
            "scheduled_order_requests_per_second": 500,
            "market_data_interval_ms_after_warmup": 100,
            "logging": "existing server/client logging enabled",
        },
        "build_directory": str(build),
        "build_type": "Release",
        "compiler": subprocess.check_output(
            [compiler, "--version"], text=True
        ).splitlines()[0],
        "platform": platform.platform(),
        "cpu_model": cpu_model,
        "git_commit": git("rev-parse", "HEAD"),
        "git_status": git("status", "--porcelain"),
        "binary_sha256": {
            name: hashlib.sha256(
                (build / name).read_bytes()
            ).hexdigest()
            for name in binaries
        },
        "affinity": affinity,
        "commands": commands,
        "exit_codes": exit_codes,
        "responses": dict(statuses),
        "samples": samples,
        "latency_metric": "order-request-to-response",
        "latency_scope": "server: after recv returns through response send completion",
        "latency_us": percentiles,
        "profiled": args.profile,
        "perf_version": (
            subprocess.check_output(
                ["perf", "--version"], text=True
            ).strip()
            if args.profile else None
        ),
    }

    result = json.dumps(summary, indent=2)
    (run / "summary.json").write_text(result + "\n")
    print(result)


if __name__ == "__main__":
    main()
