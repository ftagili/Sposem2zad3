#!/usr/bin/env sh
set -eu

PYTHON_BIN="${PYTHON:-python3}"
if ! command -v "$PYTHON_BIN" >/dev/null 2>&1 || ! "$PYTHON_BIN" -c "import sys" >/dev/null 2>&1; then
  if command -v python >/dev/null 2>&1 && python -c "import sys" >/dev/null 2>&1; then
    PYTHON_BIN=python
  elif command -v py >/dev/null 2>&1; then
    PYTHON_BIN="py -3"
  else
    echo "Python interpreter not found" >&2
    exit 1
  fi
fi

make clean
make
./spo_task3_v2 --make-image task3_sample.ntfs --source-root .. > output_make_image.txt
./spo_task3_v2 --image task3_sample.ntfs --ftp-port 2121 > output_server.txt 2>&1 &
SERVER_PID=$!
trap 'kill "$SERVER_PID" 2>/dev/null || true' EXIT

i=0
while [ $i -lt 50 ]; do
  if grep -q "FTP ready on 127.0.0.1:2121" output_server.txt 2>/dev/null; then
    break
  fi
  sleep 0.2
  i=$((i + 1))
done

eval "$PYTHON_BIN ftp_smoke.py 127.0.0.1 2121 > output_demo.txt"
wait "$SERVER_PID" || true
trap - EXIT

grep -q "^PWD /$" output_demo.txt
grep -q "^ROOT_HAS_TASK1 True$" output_demo.txt
grep -q "^TASK1_HAS_SCHEDULER True$" output_demo.txt
grep -q "^README_FIRST # SPO task 1, variant 18$" output_demo.txt
grep -q "^DATA_HAS_PEOPLE True$" output_demo.txt
grep -q "^PEOPLE_FIRST id,surname,name,patronymic,birthday$" output_demo.txt
grep -q "^PIPELINE_HAS_PIPE True$" output_demo.txt

echo "task3_variant2_fs: OK"
