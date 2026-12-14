# libfpga_demod

`libfpga_demod` is a C++17 shared library for streaming samples to and from the FPGA demodulator and configuring its registers. It uses standard C++ and the operating system's socket API. Applications can use its transport-independent interfaces with the included UDP backend.

For the SatDump plugin, supported boards, pipeline presets, and bitstreams, see the [host README](../README.md).

## Build and install

Building from the `libfpga_demod/` directory requires CMake 3.16 or later and a C++17 compiler.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
sudo cmake --install build
```

The uninstall target removes the files recorded in the latest install manifest for this build.

```sh
sudo cmake --build build --target uninstall
```

## Sample streaming

`PacketizedIqSink` sends IQPK packets through a `PacketSender`. Pass the index of the first sample in each write. The sink buffers partial packets, so call `flush()` to send the final samples at the end of a stream.

`PacketizedIqSource::read()` fills up to the supplied capacity and returns the sample count, first sample index, and any sequence discontinuity. A timeout before any samples arrive returns `std::nullopt`. Transport and protocol failures throw exceptions.

An IQPK packet has a 16-byte header with the magic `IQPK`, a 32-bit sequence number, and a 64-bit first sample index. The integer fields are big-endian. The payload contains signed 8-bit I/Q pairs. The UDP backend defaults to a 1,472-byte payload limit for a 1,500-byte IPv4 Ethernet MTU.

### FPGA output taps

Use `makeTxTapWrite()` to select the output at register `0x0030`.

| Value | `TxTap` | Output |
| --- | --- | --- |
| 0 | `cLoopback` | Raw I/Q samples. FPGA reset default. |
| 1 | `cSymbols` | Recovered symbols as signed 8-bit I and Q. |
| 2 | `cDecodedData` | Six-bit diagnostic symbols with Viterbi bits and lane-valid flags. |

Each tap uses two-byte payload records. For tap 2, include [demod_output.hpp](include/fpga_demod/demod_output.hpp) and call `unpackDemodOutputSample()` to separate diagnostic symbols, decoded bits, and their validity flags.

## Register configuration

`PacketizedConfigAccess` uses 16-byte IQCF packets for register writes, read requests, and read replies. Use `write()` for write-only commands, `read()` for register readback, and `writeVerified()` to check the affected bits of a supported register after writing it. Readback requires a compatible FPGA bitstream.

This example selects the recovered-symbol tap and verifies the write over UDP.

```cpp
#include <memory>

#include <fpga_demod/packetized_config_access.hpp>
#include <fpga_demod/udp_transport.hpp>

int main() {
  using namespace FpgaDemod;

  UdpSocketOptions options;
  options.remoteEndpoint = UdpEndpoint{"192.168.3.2", 8001};

  auto socket = std::make_shared<UdpPacketSocket>(options);
  PacketizedConfigAccess config(socket, socket);
  config.writeVerified(makeTxTapWrite(TxTap::cSymbols));
}
```

See [registers.hpp](include/fpga_demod/registers.hpp) for register addresses and helpers for control flags, loop settings, and filter coefficients.

## UDP throughput benchmarks

The standalone build enables the benchmark tools by default. Set `-DFPGA_DEMOD_BUILD_TOOLS=OFF` for a library-only build.

Use the raw UDP benchmark to measure the socket send path. The IQPK benchmark includes sample packetization in the measurement.

```sh
./build/fpga_demod_udp_send_benchmark 192.168.3.2 8000 5 1472
./build/fpga_demod_iqpk_send_benchmark 192.168.3.2 8000 5 1472
```

The arguments are destination address, port, duration in seconds, and maximum payload in bytes. An optional fifth argument sets the socket send-buffer size in bytes. Omit it or use `0` for the operating-system default.
