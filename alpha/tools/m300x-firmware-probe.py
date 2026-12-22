"""Run the DEC 3000 V7.0 firmware after the initial serial ROM copy."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("update", type=Path, help="DEC m300_v7_0.btp update")
    parser.add_argument("--sim", type=Path, default=Path("BIN/alpha"))
    parser.add_argument("--console", action="store_true",
                        help="leave the firmware running on the SIMH terminal")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        setup = (
            "set on\non error exit 1\non step ignore\n"
            "set cpu dec3000-m300x\nset cpu 128m\n"
            f'attach -r m300x "{args.update.resolve()}"\n')
        # Check firmware-visible hardware, independently of its link addresses.
        checks = (
            'expect "DEC 3000 - M300X" goto model\n'
            "set runlimit 1500M instructions\nboot cpu\nexit 1\n"
            ":model\n"
            'expect "175 MHz" goto clock\ncontinue\nexit 1\n'
            ":clock\n"
            "if M300X NVR[16]!=55 exit 1\nif M300X NVR[17]!=AA exit 1\n"
            "if M300X NVR[18]!=33 exit 1\nif M300X NVR[19]!=0F exit 1\n"
            "ex M300X NVR[16],NVR[17],NVR[18],NVR[19]\nexit 0\n")
        (work / "probe.ini").write_text(setup + ("boot cpu\n" if args.console else checks))
        subprocess.run([args.sim.resolve(), "probe.ini"], cwd=work, check=True)


if __name__ == "__main__":
    main()
