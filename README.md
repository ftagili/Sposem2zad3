# SPO task 3, variant 2 (NTFS)

This is a read-only NTFS image demo for the defense.

The teacher's simplified note about putting the previous projects into the
test data is handled by `--make-image`: it builds `task3_sample.ntfs` with
`task1_variant18`, `task2_variant18`, and `task3_variant2_fs` inside. The demo
then reads that image through the local pipe/device layer instead of walking the
host directory with `opendir`, and can expose the image through a small passive
FTP server for a regular FTP client.

For `task1_variant18` and `task2_variant18`, the builder now mirrors the full
directory tree found under `--source-root`, including nested folders and files.

## Commands

- `PWD` - print current directory inside the virtual root.
- `CWD <path>` - enter a directory.
- `CDUP` - go to parent directory.
- `LIST [path]` - detailed listing.
- `NLST [path]` - names only.
- `RETR <path>` - print a file.
- `QUIT` - stop.

## Build and demo

```bash
cd task3_variant2_fs
make clean
make
./spo_task3_v2 --make-image task3_sample.ntfs --source-root ..
./spo_task3_v2 --image task3_sample.ntfs --script demo_commands.txt
```

## FTP mode

```bash
./spo_task3_v2 --image task3_sample.ntfs --ftp-port 2121
```

After that you can connect from a regular client to `127.0.0.1:2121`.
Supported commands: `USER`, `PASS`, `SYST`, `TYPE`, `PWD`, `CWD`, `CDUP`,
`PASV`, `EPSV`, `LIST`, `NLST`, `RETR`, `SIZE`, `QUIT`.

Quick check:

```bash
sh ./test_s390x.sh
```
