# Joint kernel and DMA measurements on the STM32F411

Firmware, runner and measured data for the paper *One Instruction, Many Words: Joint Kernel and DMA Optimization for Neural Inference on Single-Bank Arm Cortex-M4 Microcontrollers*.

The firmware runs small INT8 networks while DMA moves data through the same SRAM bank, and counts CPU cycles. Three convolution kernels are compared:

| Name here | Name in the paper | Source |
|---|---|---|
| `cmsis` | CMSIS-NN | commit `8101bfd`, fetched by `make deps` |
| `reuse` | Reuse-2×3 | [fw/kernel_23.c](fw/kernel_23.c), an adapted re-implementation of the 2×3 tile of Maciá-Lillo et al. (IEEE IoT-J, 2024); not the authors' code |
| `packed` | Packed-load 2×3 | [fw/kernel_pack.c](fw/kernel_pack.c) |
| `packed_split` | the same, with each `LDM` split into `LDR`s | `-DSPLIT` |

## How the packed-load kernel arranges data

![Weights and inputs are interleaved so that one step needs one LDR and one LDM](docs/layout.svg)

The kernel computes two filters (`f`, `g`) at three input positions (`a`, `b`, `c`) at once. Both data streams are stored in the order in which the loop uses them, so two pointers are enough and every load is sequential.

- **Weights** are interleaved offline by `tools/gen_nets.py`. One `LDR` fetches two weights of each filter, and two `SXTB16` separate the filters.
- **Inputs** are interleaved at run time by `expand3()`, while they are widened from 8 to 16 bits. One `LDM` fetches one word for each of the three positions.

Even and odd indices are in separate words because `SXTB16` extracts every second byte. The order of the additions changes, but the sums do not, so the outputs are identical to CMSIS-NN. The one, two or four positions left at the end of a layer use the same layout with two positions.

## Check the numbers without a board

```
python tools/report.py
```

This needs only Python 3.8 or later. It checks that all kernels gave identical outputs, then prints the values of Tables 2 to 5, Fig. 1(d) and Fig. 2 from `results/`.

## Measure on a board

You need:
- an STM32F411 Discovery board (STM32F411VET6). No sensor, display, card or radio is attached: only the DMA traffic is real.
- Arm GNU Toolchain 13.3 (`arm-none-eabi-`), GNU make 4.3 or later and git
- STM32CubeProgrammer
- Python with `numpy`

Set these variables if the tools are not on `PATH`:

| Variable | Meaning |
|---|---|
| `CROSS` | toolchain prefix, e.g. `C:/arm/bin/arm-none-eabi-` |
| `CUBE_CLI` | path of `STM32_Programmer_CLI` |
| `STLINK_SN` | ST-LINK serial number, required if several probes are attached |

```
make deps                                      # fetch CMSIS-NN
python tools/run.py equal                      # both 2×3 kernels against CMSIS-NN on random layers
python tools/run.py stress packed --out new    # one measurement, written to new/
python tools/run.py all --out new              # everything except ST Edge AI
python tools/report.py new                     # needs a complete set of results
```

`run.py` **overwrites the Flash of the connected board**. Without `--out`, it also replaces the published files in `results/`.

| Experiment | Traffic | Used in |
|---|---|---|
| `stress` | copies without a rate limit | Tables 2, 3 |
| `copy` | 4 KB block copies at 5, 10, 20 MB/s, six DMA settings; also timer-paced copies, not used in the paper | Fig. 2(a), 2(b), Table 4 |
| `stream` | 8-bit capture, 16-bit display, both | Fig. 2(c), Table 4 |
| `wear` | sensors, SD card, radio, display and buffer refill together | Tables 4, 5 |
| `fifofull` | `stream` with the FIFO threshold at full | FIFO errors, Sec. IV |
| `scen` | the streams of `wear` one by one | Sec. III, VI |
| `image2d` | 2-D image network | Sec. III |
| `probe` | four word loads under a copy | Fig. 1(d) |

**ST Edge AI comparison.** `python tools/run.py stai` also needs ST Edge AI Core 3.0 (`STEDGEAI`: its folder) and the Python package `onnx` (`ONNXPY`: a Python that has it, if not the default). ST's generated code and library are not included, because they have their own licence.

## Files

- `fw/main.c`: clock, DMA traffic, network execution. It includes `io_main.c` (equal useful I/O) or `scen_main.c` (single streams).
- `tools/run.py`: builds, flashes and reads results over SWD. `tools/gen_nets.py` writes the networks.
- `results/EXPERIMENT_KERNEL.json`: for each network, one row per configuration in the order of `CFG` in `fw/main.c`, always as a pair: weights in Flash, then in SRAM. `min`, `max` and `mean` are cycles at 100 MHz, and `hash` identifies the output. The first lines of `tools/report.py` explain the rest.

## Limits

- Weights are pseudo-random, so the networks serve timing and bit-exactness, not accuracy.
- Results are for one chip with one SRAM bank. Bus arbitration is inferred from timing.
- `kernel_23.c` has one routine per filter length and uses the library for other lengths. Add the lengths of any new network to `KS`.
- The published `probe` data were measured with a longer list of load patterns than `tools/gen_probes.py` now generates.
