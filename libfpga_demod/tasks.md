# Remaining work

## Core driver

- Implement `convertFilterTaps()`.
- Implement `makeFilterTapWrites()`.
- Add protocol and register unit tests.

## Transport layer

- Validate `UdpPacketSocket` on Windows and macOS.
- Implement a packetized configuration sink for IQCF writes.
- Implement transport and IQ stream statistics.
- Add a local UDP loopback/integration test.

## GNU Radio C++ OOT module

- Create `fpga_iq_sink`: `std::complex<float>` input to signed 8-bit IQPK TX.
- Create `fpga_iq_source`: IQPK RX to `std::complex<float>` output.
- Create `fpga_config`: PMT-message configuration writes for controls.
- Add GRC YAML definitions and a QPSK demonstration flowgraph with QT FFT and
  constellation displays.
