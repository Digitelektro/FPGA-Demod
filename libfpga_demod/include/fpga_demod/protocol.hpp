// FPGA Ethernet application protocol declarations.
//
// These codecs deliberately have no socket, GNU Radio, or SatDump dependency.
// All fields on the Ethernet wire are big-endian.
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>

#include "fpga_demod/registers.hpp"

namespace FpgaDemod {

constexpr std::array<uint8_t, 4> cIqPacketMagic = {'I', 'Q', 'P', 'K'};
constexpr std::array<uint8_t, 4> cConfigPacketMagic = {'I', 'Q', 'C', 'F'};
constexpr uint8_t cConfigProtocolVersion = 1;
constexpr uint8_t cConfigWriteCommand = 1;
constexpr uint8_t cConfigReadCommand = 2;
constexpr uint8_t cConfigReadResponse = 3;

constexpr size_t cIqPacketHeaderBytes = 16;
constexpr size_t cConfigPacketBytes = 16;
constexpr size_t cIqSampleBytes = 2;

// One two-byte FPGA output record containing loopback I/Q, recovered symbol I/Q,
// or recovered symbols packed with decoded bits, according to the selected TX tap.
using IqSample = std::complex<int8_t>;

struct IqPacketHeader {
  uint32_t sequence = 0;
  uint64_t firstSampleIndex = 0;
};

struct ConfigReadPacketHeader {
  uint16_t address;
  uint8_t status;
  uint32_t requestId;
  uint32_t value;
};

// Non-owning result of decodeIqPacket. payloadData remains valid only as long
// as the caller keeps the received UDP datagram buffer alive. It is kept as
// wire bytes rather than reinterpreting it as std::complex<int8_t>, whose
// object layout is not guaranteed by the C++ standard.
struct IqPacketView {
  IqPacketHeader header;
  const uint8_t* payloadData = nullptr;
  size_t sampleCount = 0;
};

enum class ParseError {
  cNone,
  cInvalidArgument,
  cPacketTooShort,
  cBadMagic,
  cOddPayloadLength,
  cBadConfigLength,
  cBadConfigVersion,
  cBadConfigCommand,
  cBadConfigReservedBytes,
  cBadConfigStrobe,
  cOutputBufferTooSmall,
};

constexpr void writeBigEndian16(uint8_t* output, uint16_t value) noexcept {
  output[0] = static_cast<uint8_t>(value >> 8);
  output[1] = static_cast<uint8_t>(value);
}

constexpr void writeBigEndian24(uint8_t* output, uint32_t value) noexcept {
  output[0] = static_cast<uint8_t>(value >> 16);
  output[1] = static_cast<uint8_t>(value >> 8);
  output[2] = static_cast<uint8_t>(value);
}

constexpr void writeBigEndian32(uint8_t* output, uint32_t value) noexcept {
  output[0] = static_cast<uint8_t>(value >> 24);
  output[1] = static_cast<uint8_t>(value >> 16);
  output[2] = static_cast<uint8_t>(value >> 8);
  output[3] = static_cast<uint8_t>(value);
}

constexpr void writeBigEndian64(uint8_t* output, uint64_t value) noexcept {
  output[0] = static_cast<uint8_t>(value >> 56);
  output[1] = static_cast<uint8_t>(value >> 48);
  output[2] = static_cast<uint8_t>(value >> 40);
  output[3] = static_cast<uint8_t>(value >> 32);
  output[4] = static_cast<uint8_t>(value >> 24);
  output[5] = static_cast<uint8_t>(value >> 16);
  output[6] = static_cast<uint8_t>(value >> 8);
  output[7] = static_cast<uint8_t>(value);
}

constexpr uint32_t readBigEndian32(const uint8_t* input) noexcept {
  return (static_cast<uint32_t>(input[0]) << 24) | (static_cast<uint32_t>(input[1]) << 16) | (static_cast<uint32_t>(input[2]) << 8) | static_cast<uint32_t>(input[3]);
}

constexpr uint16_t readBigEndian16(const uint8_t* input) noexcept {
  return static_cast<uint16_t>((static_cast<uint16_t>(input[0]) << 8) | static_cast<uint16_t>(input[1]));
}

constexpr uint32_t readBigEndian24(const uint8_t* input) noexcept {
  return static_cast<uint32_t>((static_cast<uint32_t>(input[0]) << 16) | (static_cast<uint32_t>(input[1]) << 8) | static_cast<uint32_t>(input[2]));
}

constexpr uint64_t readBigEndian64(const uint8_t* input) noexcept {
  return (static_cast<uint64_t>(input[0]) << 56) | (static_cast<uint64_t>(input[1]) << 48) | (static_cast<uint64_t>(input[2]) << 40) | (static_cast<uint64_t>(input[3]) << 32) | (static_cast<uint64_t>(input[4]) << 24)
         | (static_cast<uint64_t>(input[5]) << 16) | (static_cast<uint64_t>(input[6]) << 8) | static_cast<uint64_t>(input[7]);
}

// IQPK itself has no transport-specific maximum frame size. Each transport
// selects a maximumPacketBytes value, then uses these helpers to packetize
// complex samples without embedding an Ethernet or USB assumption here.
constexpr bool isValidIqPacketBytes(size_t packetBytes) {
  return packetBytes >= cIqPacketHeaderBytes && ((packetBytes - cIqPacketHeaderBytes) % cIqSampleBytes) == 0;
}

constexpr size_t maximumIqSamplesForPacket(size_t maximumPacketBytes) {
  return maximumPacketBytes < cIqPacketHeaderBytes ? 0 : (maximumPacketBytes - cIqPacketHeaderBytes) / cIqSampleBytes;
}

constexpr size_t iqPacketBytesForSamples(size_t sampleCount) {
  return cIqPacketHeaderBytes + sampleCount * cIqSampleBytes;
}

inline IqSample sampleAt(const IqPacketView& packet, size_t sampleIndex) {
  const size_t byteIndex = sampleIndex * 2;
  return {static_cast<int8_t>(packet.payloadData[byteIndex]), static_cast<int8_t>(packet.payloadData[byteIndex + 1])};
}

// Create one complete UDP payload: IQPK | sequence:u32 | index:u64 | I/Q...
// No allocation is performed. output may be a reusable buffer sized for the
// active transport's configured maximum packet length; packetBytes receives
// the actual IQPK frame length on success.
ParseError encodeIqPacket(const IqPacketHeader& header, const IqSample* samples, size_t sampleCount, uint8_t* output, size_t outputCapacity, size_t& packetBytes);

// Decode and validate one IQPK frame without allocating or copying it. output
// remains unchanged if validation fails.
ParseError decodeIqPacket(const uint8_t* data, size_t size, IqPacketView& output);

// Create the exact 16-byte IQCF configuration frame accepted by the FPGA.
std::array<uint8_t, cConfigPacketBytes> encodeConfigWrite(const ConfigWrite& write);

// Decode an IQCF frame. output remains unchanged if validation fails. This is
// useful for protocol tests and future FPGA configuration monitoring, even
// though current FPGA firmware is write-only.
ParseError decodeConfigWrite(const uint8_t* data, size_t size, ConfigWrite& output);

ParseError decodeConfigReadResponse(const uint8_t* data, size_t size, ConfigReadPacketHeader& output);

std::array<uint8_t, cConfigPacketBytes> encodeConfigRead(uint16_t address, uint32_t requestId);

} // namespace FpgaDemod
