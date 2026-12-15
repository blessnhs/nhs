"""Populate private GPT images for the JG OS File Explorer QEMU test."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

MIB = 1024 * 1024
PARTITION_MIB = 48
SECTORS_PER_MIB = MIB // 512


def run(*args):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL)


def fixture_paths(label):
    yield "DouZone/Wehago/2026/12/Reports"
    yield "DouZone/Wehago/2026/12/Empty Folder"
    yield "DouZone/Wehago/2026/12/Archive"
    yield "DouZone/Wehago/2025/12/Reports"
    yield "DouZone/Client Data/Projects/Q4/Attachments"
    yield "Long Folder Name for Explorer Navigation/Quarterly Reports and Supporting Files/2026 December/Shared Documents/Final Review"
    yield "Unicode Examples/업무 자료/정산 내역"
    for index in range(1, 26):
        yield f"Projects/Project {index:02d}/Deliverables/Review"
    for index in range(1, 33):
        yield f"{label} Catalog/Folder {index:02d}"
    for index in range(1, 9):
        yield f"Service Data {index:02d}/Input/Processed"


def populate_ntfs(partition, mountpoint, paths):
    run("ntfs-3g", str(partition), str(mountpoint))
    try:
        for folder in paths:
            (mountpoint / folder).mkdir(parents=True, exist_ok=True)
        reports = mountpoint / "DouZone/Wehago/2026/12/Reports"
        for index in range(1, 31):
            (reports / f"Report {index:02d}.txt").write_text(
                f"JG OS explorer fixture report {index:02d}\n", encoding="utf-8"
            )
    finally:
        run("umount", str(mountpoint))


def populate_fat(partition, work, paths):
    directories = set()
    for folder in paths:
        path = Path(folder)
        directories.add(path)
        directories.update(parent for parent in path.parents if parent != Path("."))
    ordered = sorted(directories, key=lambda folder: (len(folder.parts), str(folder)))
    run("mmd", "-i", str(partition), *(f"::/{folder}" for folder in ordered))
    for index in range(1, 31):
        source = work / f"Report {index:02d}.txt"
        source.write_text(f"JG OS explorer fixture report {index:02d}\n", encoding="utf-8")
        run("mcopy", "-i", str(partition), str(source), "::/DouZone/Wehago/2026/12/Reports/")


def build_disk(work, output, name, partitions):
    disk = work / name
    with disk.open("wb") as stream:
        stream.truncate((2 + PARTITION_MIB * len(partitions)) * MIB)
    mountpoint = work / "mount"
    mountpoint.mkdir(exist_ok=True)
    for number, (filesystem, label) in enumerate(partitions, start=1):
        start = (1 + (number - 1) * PARTITION_MIB) * SECTORS_PER_MIB
        end = start + PARTITION_MIB * SECTORS_PER_MIB - 1
        partition = work / "partition.img"
        with partition.open("wb") as stream:
            stream.truncate(PARTITION_MIB * MIB)
        if filesystem == "NTFS":
            run("mkntfs", "-F", "-Q", "-L", label, str(partition))
            populate_ntfs(partition, mountpoint, fixture_paths(label))
        else:
            run("mkfs.vfat", "-F", "32", "-n", label, str(partition))
            populate_fat(partition, work, fixture_paths(label))
        run("sgdisk", "-n", f"{number}:{start}:{end}", "-t", f"{number}:0700",
            "-c", f"{number}:{label}", str(disk))
        with disk.open("r+b") as target, partition.open("rb") as source:
            target.seek(start * 512)
            shutil.copyfileobj(source, target)
    disk.chmod(0o644)
    os.replace(disk, output / name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=Path("/var/tmp/jgos-explorer-fixture"))
    output = parser.parse_args().output
    if os.geteuid() != 0:
        parser.error("Run with sudo so ntfs-3g can mount the temporary NTFS images.")
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="jgos-tree-", dir=output) as scratch:
        work = Path(scratch)
        build_disk(work, output, "sata.img",
                   [("NTFS", "WORK"), ("FAT32", "SHARED"), ("NTFS", "ARCHIVE")])
        build_disk(work, output, "usb.img",
                   [("FAT32", "USB_FAT"), ("NTFS", "USB_NTFS")])
    print(f"Created {output / 'sata.img'} and {output / 'usb.img'}")


if __name__ == "__main__":
    main()
