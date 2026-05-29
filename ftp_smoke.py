import ftplib
import sys


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: ftp_smoke.py HOST PORT", file=sys.stderr)
        return 2

    host = sys.argv[1]
    port = int(sys.argv[2])
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=10)
    ftp.login("anonymous", "anonymous@example.com")

    root_dir = ftp.pwd()
    root_list = []
    ftp.retrlines("LIST", root_list.append)

    ftp.cwd("task1_variant18")
    task1_names = ftp.nlst()
    readme_lines = []
    ftp.retrlines("RETR README.md", readme_lines.append)

    ftp.cwd("/task2_variant18/data")
    data_names = ftp.nlst()
    people_lines = []
    ftp.retrlines("RETR people.csv", people_lines.append)

    ftp.cwd("/task2_variant18")
    pipeline_lines = []
    ftp.retrlines("RETR spo_task2_v18_pipeline.src", pipeline_lines.append)
    ftp.quit()

    print("PWD", root_dir)
    print("ROOT_HAS_TASK1", any("task1_variant18" in line for line in root_list))
    print("TASK1_HAS_SCHEDULER", "scheduler.c" in task1_names)
    print("README_FIRST", readme_lines[0] if readme_lines else "")
    print("DATA_HAS_PEOPLE", "people.csv" in data_names)
    print("PEOPLE_FIRST", people_lines[0] if people_lines else "")
    print(
        "PIPELINE_HAS_PIPE",
        any("Pipe rawTypesPipe = openTypesCsvPipe();" in line for line in pipeline_lines),
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
