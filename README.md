# FPGA demodulator for SatDump

This project enables live demodulation and decoding of high-symbol-rate signals, such X-band downlinks of weather satellites. Processing these passes offline previously meant recording baseband files that could exceed 50 GB and take nearly an hour to demodulate. The FPGA recovers symbols and can run Viterbi decoding. SatDump displays the constellation and SNR, decodes frames, and generates products.

This repository contains the [C++17 host driver](libfpga_demod/), which handles FPGA configuration and sample transport, and the [SatDump plugin](satdump-fpga-demod/). The FPGA HDL is maintained privately. Prebuilt bitstreams are available below.

## Supported hardware

| Hardware | How it connects to SatDump |
| --- | --- |
| **Nuand bladeRF 2.0 micro xA4** | The **bladeRF FPGA** Recorder source sends raw IQ from RX1 to the waterfall and recording path and receives FPGA-demodulated symbols from RX2 over USB. |
| **B210 variants from LibreSDR and OpenSourceSDRLab** | The **USRP FPGA** Recorder source uses one UHD receive channel for the waterfall and recording path and delivers FPGA-demodulated symbols or decoded bits to the live pipeline. |
| **Sipeed Tang Mega 60K** | The optional Ethernet pipeline sends live or recorded IQ to the FPGA over UDP and receives demodulated symbols or decoded bits. The live SDR is selected through SatDump. |

## FPGA bitstreams

| Hardware | Bitstream | Tested |
| --- | --- | --- |
| bladeRF 2.0 micro xA4 | [demodxA4.rbf](bitstreams/bladerf-micro-a4/demodxA4.rbf) | Yes |
| LibreSDR B210 (Artix-7 XC7A100T) | [usrp_b210_fpga.bin](bitstreams/libresdr/XC7A100T/usrp_b210_fpga.bin) | Yes |
| LibreSDR B210 (Artix-7 XC7A200T) | [usrp_b210_fpga.bin](bitstreams/libresdr/XC7A200T/usrp_b210_fpga.bin) | No |
| OpenSourceSDRLab B210 (Artix-7 XC7A75T) | [usrp_b210_fpga.bin](bitstreams/OpenSourceSdrLab/XC7A75T/usrp_b210_fpga.bin) | No |
| OpenSourceSDRLab B210 (Artix-7 XC7A200T) | [usrp_b210_fpga.bin](bitstreams/OpenSourceSdrLab/XC7A200T/usrp_b210_fpga.bin) | No |
| Tang Mega 60K | [tangmega60k_demodulator](bitstreams/tang-mega-60k/tangmega60k_demodulator.zip) | Yes |

The LibreSDR FPGA design is derived from lmesserStep's project. [LibreSDRB210](https://github.com/lmesserStep/LibreSDRB210)

The OpenSourceSDRLab FPGA designs are derived from OpenSourceSDRLab's project. [USRP-B210-Artix-7-AD9361](https://github.com/OpenSourceSDRLab/USRP-B210-Artix-7-AD9361)

### bladeRF FPGA update

The bladeRF plugin requires **libbladeRF 2.6.0** or newer and FX3 firmware 2.6.0. Check the installed version with `bladeRF-cli --lib-version`.

Follow Nuand’s official guides to update the bladeRF host software and FX3 firmware.

With SatDump stopped, run these commands from the host repository directory. The lowercase `-l` loads the bitstream until the device is reset or unplugged.

```sh
bladeRF-cli -l bitstreams/bladerf-micro-a4/demodxA4.rbf
```

For automatic loading at power-up, use uppercase `-L` to write the bitstream to the board's SPI flash, then unplug and reconnect the device. [Nuand FPGA autoloading guide](https://github.com/Nuand/bladeRF/wiki/FPGA-Autoloading)

```sh
bladeRF-cli -L bitstreams/bladerf-micro-a4/demodxA4.rbf
```

## Build and install

### Build the plugin for an installed SatDump

Use a recent SatDump 2.x build with its development headers and VOLK installed. The reference source revision is the [SatDump submodule](external/SatDump/) pinned by this repository.

For B210 support, install the UHD development files (for example, `libuhd-dev` on Debian or Ubuntu) before configuring either build below. The USRP FPGA source and its pipelines are included when CMake finds UHD.

```sh
cmake -S . -B build/plugin
cmake --build build/plugin --parallel
sudo cmake --install build/plugin
```

By default, the install uses the detected SatDump prefix and library directory. The plugin goes into `<libdir>/satdump/plugins/` and the enabled pipeline files go into `<prefix>/share/satdump/resources/pipelines/`.

| CMake option | Purpose |
| --- | --- |
| `-DFPGA_DEMOD_BUILD_TANG_MEGA_60K=OFF` | Build the Tang Mega 60K UDP demodulator and install its pipelines. Default is `OFF`. |
| `-DFPGA_DEMOD_ENABLE_BLADERF=ON` | Skip the bladeRF Recorder source, symbol processing module, and their pipelines. Default is `ON`. |
| `-DFPGA_DEMOD_ENABLE_USRP=ON` | Build the USRP FPGA Recorder source and symbol processing module, and install their pipelines when UHD is available. Default is `ON`. |
| `-DFPGA_DEMOD_BUILD_SATDUMP_PLUGIN=ON` | Build and install the host driver by itself. Default is `ON`. |

To uninstall the files recorded by the latest install from this build directory:

```sh
cmake --build build/plugin --target uninstall
```

### Build SatDump and the plugin from source

Initialize the pinned SatDump submodule and install the [SatDump build dependencies](external/SatDump/README.md). The script builds and stages `libfpga_demod` locally before building SatDump with the plugin.

```sh
git submodule update --init --recursive
./build_satdump.sh
sudo cmake --install build/libfpga_demod
sudo cmake --install build/satdump
```

The script uses the available processors by default. Set `CMAKE_BUILD_PARALLEL_LEVEL` to limit parallel jobs, or pass `--configure-only` as the first argument to stop after configuring SatDump.

## Satellite pipelines

The [pipeline presets](satdump-fpga-demod/resources/pipelines/) contain the decoder options for each hardware variant. Add a pipeline JSON file to configure another satellite.

| Satellite | Service | Modulation | bladeRF sample rate | B210 sample rate |
| --- | --- | --- | --- | --- |
| Aqua | Direct Broadcast | OQPSK | 15 Msps | 15 Msps |
| Suomi NPP / JPSS-1 | HRD | QPSK | 25 Msps | 35 Msps |
| JPSS-2 | HRD | OQPSK | 40 Msps | 55 Msps |
| FengYun-3 D/E/F/H | AHRPT | QPSK | 55 Msps | 61.44 Msps |
| FengYun-3 G | AHRPT | QPSK | 15 Msps | 15 Msps |
| Elektro-L | RDAS | BPSK | 55 Msps | 55 Msps |
| Arktika-M | RDAS | BPSK | 55 Msps | 55 Msps |

On B210 hardware, the RX sample rate sets the DSP clock. With FPGA Viterbi enabled, use **35 Msps** for Suomi NPP / JPSS-1 and **55 Msps** for JPSS-2 in the Recorder. The rate-1/2 Viterbi decoder needs a DSP clock at twice the symbol rate to sustain traceback.

For FengYun-3 D/E/F/H on B210 hardware, use **61.44 Msps** in the Recorder. The rate-3/4 Viterbi decoder needs a DSP clock at 1.5 times the symbol rate to sustain traceback.

## Using the plugin

### bladeRF 2.0 micro xA4

**Connect the RF signal to RX1. Only the physical RX1 input is currently supported.** RX1 remains available as a normal raw IQ stream for SatDump's waterfall and recording. The FPGA demodulates the same RX1 signal and sends the resulting data to the decoder over the logical RX2 stream.

In the SatDump Recorder, select **bladeRF FPGA**. Set the sample rate and downconverter offset for the signal, then choose its **(bladeRF FPGA)** live pipeline.

### B210

B210-compatible boards come in several hardware variants. Choose an image that matches both the board family and the FPGA part. For example, LibreSDR and OpenSourceSDRLab each have their own XC7A200T image. Check the board documentation or the part number printed on the FPGA.

1. Copy the matching bitstream into a separate directory containing your UHD firmware images. Each variant uses the filename `usrp_b210_fpga.bin` so UHD can load it when SatDump opens the radio.
2. In SatDump's **USRP SDR** settings, clear **Use default UHD firmware images path** and set **UHD Images Path** to that directory.
3. Connect the RF signal to the physical **RX1 SMA**. The FPGA source selects UHD subdevice `A:A`, streamer channel `0`, and UHD antenna `RX2` to receive from the demodulator on `radio_0`. Subdevice `A:B` uses the stock RX/TX path on `radio_1`.
4. In the Recorder, select **USRP FPGA** and set the sample rate and downconverter offset for the signal. Start reception and choose the matching **(USRP FPGA)** live pipeline.

With **TAP 0** selected (default after the bitstream is loaded), the FPGA passes the normal IQ stream through unchanged. Both **RX1** and **RX2** can be used with stock UHD applications and SatDump's standard USRP source.

**PORT 1 TX is unavailable** with the LibreSDR demodulator bitstream. Its transmit path was removed to free FPGA resources.

### Tang Mega 60K

Load the Tang Mega 60K bitstream and build with `-DFPGA_DEMOD_BUILD_TANG_MEGA_60K=ON`.

Connect the board to a **dedicated Ethernet interface** on the host. A spare Ethernet port or a USB Ethernet adapter works. Use a static IPv4 address on that interface.

| Setting | Value |
| --- | --- |
| FPGA address | `192.168.3.2` |
| Host Ethernet address | `192.168.3.100/24` |
| Subnet | `192.168.3.0/24` (netmask `255.255.255.0`) |
| Gateway and DNS | Leave unset for the FPGA link |

Keep Wi-Fi or your other network interface on a different subnet so the host routes traffic for `192.168.3.2` through the dedicated interface. On Linux, run `ip route get 192.168.3.2` and check that it shows the dedicated interface and `src 192.168.3.100`.

Select the corresponding **FPGA** pipeline in SatDump. The defaults send IQ to UDP port `8000` and configuration commands to UDP port `8001` on the board. The host listens for demodulated data on UDP port `8002`. To bind that listener to the dedicated interface's address, set `fpga_bind_address` to `192.168.3.100` in the pipeline parameters.

## Support

If you find the project useful, you can [support DigitElektro on Ko-fi](https://ko-fi.com/digitelektro).
