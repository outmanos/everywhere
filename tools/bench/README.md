# Benchmarks

The scripts and results behind the speed numbers on [everywhere.outmanos.com](https://everywhere.outmanos.com). What they measure, and what they don't, is on its [methodology page](https://everywhere.outmanos.com/benchmarks.html).

## Linux

`compare-linux.py` times Everywhere, plocate, ripgrep, fd, find and grep on the same files. You'll need those programs, `bwrap` and Rust. No root needed.

```bash
python3 tools/bench/compare-linux.py /tmp/everywhere-bench > result.json
```

It builds Everywhere, makes 400,000 files with `make-fixture.py`, and runs everything in a container, so it doesn't touch your own index. Delete the folder afterwards. If you use a laptop, plug it in.

## Windows

`ipc-bench.ps1` asks Everything and Everywhere the same searches through Everything's own interface. How to run it is written at its top.

## Results

| File | What |
|---|---|
| [linux-2026-12-31.json](results/linux-2026-12-31.json) | The Linux numbers on the site |
| [linux-2026-12-31-first.json](results/linux-2026-12-31-first.json) | The run just before |
| [linux-2026-12-31-battery.json](results/linux-2026-12-31-battery.json) | The same laptop on battery |
| [windows-2026-11-22.csv](results/windows-2026-11-22.csv) | The Windows numbers on the site |
