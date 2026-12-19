"""Exercise the normal Makefile compiler definitions with C and C++ fixtures."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp)
    (directory / "Makefile").write_text(f"TOP_DIR := {root}\ninclude $(TOP_DIR)/Makefile.globals\n" + """
%.o: %.c
	$(CC) -DCONFIG_5D4=1 -MD -MF $*.d -c $< -o $@
%.o: %.cpp
	$(CXX) -DCONFIG_5D4=1 -MD -MF $*.d -c $< -o $@
""")
    (directory / "normal.c").write_text("int f(void) { return 1; }")
    subprocess.run(["make", "-s", "ML_ANALYZE=0", "normal.o"], cwd=tmp, check=True)
    assert not (directory / "normal.analyzer.log").exists()
    for lang in ("c", "cpp"):
        for case, code in (("ok", "int f(int x){ return x + 1; }"),
                           ("bad", "int f(void){ int *p = 0; return *p; }")):
            name = f"{case}_{lang}"
            (directory / f"{name}.{lang}").write_text(code)
            obj = directory / f"{name}.o"
            result = subprocess.run(["make", "-s", "ML_ANALYZE=1", obj.name], cwd=tmp, capture_output=True, text=True)
            assert (result.returncode == 0) == (case == "ok"), result.stderr
            assert obj.exists() == (case == "ok")
            assert obj.with_suffix(".d").exists() == (case == "ok")
            report = obj.with_suffix(".analyzer.log").read_text()
            assert ("-Wanalyzer-null-dereference" in report) == (case == "bad")
print("C and C++ analyzer pass, fail and dependency checks passed")
