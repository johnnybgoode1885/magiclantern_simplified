"""Analyze each ARM C or C++ translation unit before emitting its object."""
import os
from pathlib import Path
import subprocess
import sys

# Analyze before optimization can fold away undefined paths. Keep the
# production compile separate so analysis never changes camera codegen.
CHECKS = [
    "-O0", "-g0", "-fanalyzer", "-fanalyzer-transitivity",
    "-fanalyzer-fine-grained", "-fno-analyzer-suppress-followups",
    "-fanalyzer-verbosity=3", "-fanalyzer-show-duplicate-count",
    "-Wanalyzer-too-complex", "-Wanalyzer-symbol-too-complex",
    "--param=analyzer-max-recursion-depth=4",
    "--param=analyzer-max-enodes-per-program-point=12",
    "--param=analyzer-bb-explosion-factor=8",
    "--param=analyzer-max-constraints=40",
    "-Wno-error", "-fdiagnostics-color=never",
]


def analyze(cc, args):
    pos = args.index("-o")
    obj = Path(args[pos + 1])
    report = obj.with_suffix(".analyzer.log")
    # Avoid touching either the compiler's depfile or its object.
    opts = []
    skip = False
    for arg in args:
        if skip:
            skip = False
        elif arg in ("-MF", "-MT", "-MQ", "-o"):
            skip = True
        elif arg not in ("-c", "-MD", "-MMD", "-MP", "-fstack-usage", "-fcallgraph-info=su") and not arg.startswith("-Wp,-M"):
            opts.append(arg)
    with report.open("w") as out:
        result = subprocess.run([cc, *opts, *CHECKS, "-S", "-o", os.devnull], stderr=out)
    # Keep complete event paths and search-limit notices in the report.
    # Other cameras and third-party modules have outstanding findings.
    block = "-DCONFIG_5D4=1" in args
    failed = result.returncode != 0
    seen = set()
    for line in report.read_text(errors="replace").splitlines():
        if "error:" in line or ("warning:" in line and "too-complex]" not in line):
            if line not in seen:
                print(line, file=sys.stderr)
                seen.add(line)
            if block and "[-Wanalyzer-" in line and "[-Wanalyzer-infinite-loop]" not in line:
                failed = True
    if failed:
        sys.exit(f"Analysis failed for {obj}. See {report.resolve()}")


if __name__ == "__main__":
    cc, *args = sys.argv[1:]
    if "-c" in args and "-o" in args and any(
            a.endswith((".c", ".cc", ".cpp", ".cxx", ".C")) for a in args):
        analyze(cc, args)
    os.execvp(cc, [cc, *args])
