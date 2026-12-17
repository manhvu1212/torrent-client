"""Runs the Windows builds of the fuzz targets in Windows Sandbox, without a network.

  python bench/fuzz_sandbox.py <folder with api.exe ...> <seconds per target> [targets, default: feed ip_list api connection]

Never run these programs directly on a computer that is in use: their inputs delete files and open any address.
Uses the inputs that the Linux runs have collected (Docker volume tc-fuzz-corpus), when there are any.
"""
import pathlib
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
JOBS = 3
SCRIPT = r'''
$seconds, $targets = SECONDS, @(TARGETS)
Copy-Item C:\fuzz\in C:\work -Recurse
$env:ASAN_OPTIONS = 'detect_container_overflow=0'
foreach ($t in $targets) {
  New-Item -ItemType Directory -Force C:\work\corpus\$t, C:\work\seeds\$t, C:\fuzz\out\$t | Out-Null
  $arguments = "-max_total_time=$seconds -timeout=30 -rss_limit_mb=4000 -print_final_stats=1 -reload=1 -detect_leaks=0 -max_len=20000 -artifact_prefix=C:\fuzz\out\$t\ "
  if (Test-Path C:\work\seeds\$t.dict) { $arguments += "-dict=C:\work\seeds\$t.dict " }
  $running = 1..JOBS | ForEach-Object {
    Start-Process C:\work\$t.exe "$arguments C:\work\corpus\$t C:\work\seeds\$t" -PassThru -WindowStyle Hidden -WorkingDirectory C:\work -RedirectStandardError C:\fuzz\out\$t\$_.log -RedirectStandardOutput C:\fuzz\out\$t\$_.out
  }
  $running | Wait-Process
}
'end' | Out-File C:\fuzz\out\end.txt
'''


def main():
    build, seconds = pathlib.Path(sys.argv[1]).resolve(), int(sys.argv[2])
    targets = sys.argv[3:] or ["feed", "ip_list", "api", "connection"]
    work = ROOT / "build" / "fuzz-sandbox"
    shutil.rmtree(work, ignore_errors=True)
    (work / "in").mkdir(parents=True)
    (work / "out").mkdir()
    for t in targets:
        for ending in (".exe", ".pdb"):
            shutil.copy2(build / (t + ending), work / "in")
    compiler = sorted(pathlib.Path(r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC").glob(r"*\bin\Hostx64\x64"))[-1]
    for helper in ("clang_rt.asan_dynamic-x86_64.dll", "llvm-symbolizer.exe", "msdia140.dll"):
        if (compiler / helper).exists():
            shutil.copy2(compiler / helper, work / "in")
    for library in ("vcruntime140.dll", "vcruntime140_1.dll"):  # for the sanitizer; a fresh Windows does not have them
        shutil.copy2(pathlib.Path(r"C:\Windows\System32") / library, work / "in")
    subprocess.run([sys.executable, str(ROOT / "core/fuzz/seeds.py"), str(ROOT / "core/openapi.json"), str(work / "in/seeds")], check=True)
    (work / "in/corpus").mkdir()
    subprocess.run(["docker", "run", "--rm", "-v", "tc-fuzz-corpus:/corpus", "-v", f"{work / 'in/corpus'}:/to", "--entrypoint", "sh", "tc-fuzz", "-c",
                    f"for t in {' '.join(targets)}; do [ -d /corpus/$t ] && mkdir -p /to/$t && find /corpus/$t -type f -size -20k | head -4000 | xargs -r cp -t /to/$t; done; true"], check=False)
    (work / "run.ps1").write_text(SCRIPT.replace("SECONDS", str(seconds)).replace("TARGETS", ", ".join(f"'{t}'" for t in targets)).replace("JOBS", str(JOBS)))
    (work / "fuzz.wsb").write_text(
        "<Configuration><VGpu>Disable</VGpu><Networking>Disable</Networking><ClipboardRedirection>Disable</ClipboardRedirection><MemoryInMB>6144</MemoryInMB>"
        f"<MappedFolders><MappedFolder><HostFolder>{work}</HostFolder><SandboxFolder>C:\\fuzz</SandboxFolder></MappedFolder></MappedFolders>"
        "<LogonCommand><Command>powershell -ExecutionPolicy Bypass -File C:\\fuzz\\run.ps1</Command></LogonCommand></Configuration>")
    subprocess.run(["cmd", "/c", "start", "", str(work / "fuzz.wsb")], check=True)
    end = time.monotonic() + len(targets) * (seconds + 60) + 240
    while time.monotonic() < end and not (work / "out/end.txt").exists():
        time.sleep(3)
    print("finished" if (work / "out/end.txt").exists() else "TIMEOUT")
    bad = 0
    for t in targets:
        logs = [p.read_text(errors="replace") for p in sorted((work / "out" / t).glob("*.log"))]
        runs = sum(int(line.split()[-1]) for log in logs for line in log.splitlines() if "number_of_executed_units" in line)
        findings = [p.name for p in (work / "out" / t).iterdir() if p.suffix not in (".log", ".out")]
        bad += len(findings) + (runs == 0)
        print(f"{t}: {runs} runs, findings {findings}{'' if runs else '  <- DID NOT RUN'}")
        for log in logs:
            lines = log.splitlines()
            at = next((i for i, line in enumerate(lines) if "ERROR:" in line or "FAILED:" in line), None)
            if at is not None:
                print("\n".join("  " + line[:240] for line in lines[at:at + 14]))
                break
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
