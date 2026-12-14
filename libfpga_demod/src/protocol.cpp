#include "fpga_demod/protocol.hpp"

#include <limits>

namespace FpgaDemod {

ParseError encodeIqPacket(const IqPacketHeader& header, const IqSample* samples, size_t sampleCount, uint8_t* output, size_t outputCapacity, size_t& packetBytes) {
  packetBytes = 0;

  if (output == nullptr || (sampleCount != 0 && samples == nullptr)) {
    return ParseError::cInvalidArgument;
  }

  if (sampleCount > (std::numeric_limits<size_t>::max() - cIqPacketHeaderBytes) / cIqSampleBytes) {
    return ParseError::cOutputBufferTooSmall;
  }

  const size_t requiredBytes = iqPacketBytesForSamples(sampleCount);
  if (requiredBytes > outputCapacity) {
    return ParseError::cOutputBufferTooSmall;
  }

  output[0] = cIqPacketMagic[0];
  output[1] = cIqPacketMagic[1];
  output[2] = cIqPacketMagic[2];
  output[3] = cIqPacketMagic[3];
  writeBigEndian32(output + 4, header.sequence);
  writeBigEndian64(output + 8, header.firstSampleIndex);

  for (size_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex) {
    const size_t byteIndex = cIqPacketHeaderBytes + sampleIndex * cIqSampleBytes;
    output[byteIndex] = static_cast<uint8_t>(samples[sampleIndex].real());
    output[byteIndex + 1] = static_cast<uint8_t>(samples[sampleIndex].imag());
  }

  packetBytes = requiredBytes;
  return ParseError::cNone;
}

ParseError decodeIqPacket(const uint8_t* data, size_t size, IqPacketView& output) {
  if (data == nullptr) {
    return ParseError::cInvalidArgument;
  }

  if (size < cIqPacketHeaderBytes) {
    return ParseError::cPacketTooShort;
  }

  if (data[0] != cIqPacketMagic[0] || data[1] != cIqPacketMagic[1] || data[2] != cIqPacketMagic[2] || data[3] != cIqPacketMagic[3]) {
    return ParseError::cBadMagic;
  }

  if (((size - cIqPacketHeaderBytes) % cIqSampleBytes) != 0) {
    return ParseError::cOddPayloadLength;
  }

  IqPacketView decoded;
  decoded.header.sequence = readBigEndian32(data + 4);
  decoded.header.firstSampleIndex = readBigEndian64(data + 8);
  decoded.payloadData = data + cIqPacketHeaderBytes;
  decoded.sampleCount = (size - cIqPacketHeaderBytes) / cIqSampleBytes;
  output = decoded;
  return ParseError::cNone;
}

std::array<uint8_t, cConfigPacketBytes> encodeConfigWrite(const ConfigWrite& write) {
  std::array<uint8_t, cConfigPacketBytes> packet = {};

  packet[0] = cConfigPacketMagic[0];
  packet[1] = cConfigPacketMagic[1];
  packet[2] = cConfigPacketMagic[2];
  packet[3] = cConfigPacketMagic[3];
  packet[4] = cConfigProtocolVersion;
  packet[5] = cConfigWriteCommand;
  writeBigEndian16(packet.data() + 6, write.address);
  packet[8] = static_cast<uint8_t>(write.byteStrobe & 0x0FU);
  writeBigEndian32(packet.data() + 12, write.value);
  return packet;
}

ParseError decodeConfigWrite(const uint8_t* data, size_t size, ConfigWrite& output) {
  if (data == nullptr) {
    return ParseError::cInvalidArgument;
  }

  if (size < cConfigPacketBytes) {
    return ParseError::cPacketTooShort;
  }

  if (size != cConfigPacketBytes) {
    return ParseError::cBadConfigLength;
  }

  if (data[0] != cConfigPacketMagic[0] || data[1] != cConfigPacketMagic[1] || data[2] != cConfigPacketMagic[2] || data[3] != cConfigPacketMagic[3]) {
    return ParseError::cBadMagic;
  }

  if (data[4] != cConfigProtocolVersion) {
    return ParseError::cBadConfigVersion;
  }

  if (data[5] != cConfigWriteCommand) {
    return ParseError::cBadConfigCommand;
  }

  if ((data[8] & 0xF0U) != 0 || data[8] == 0) {
    return ParseError::cBadConfigStrobe;
  }

  if (data[9] != 0 || data[10] != 0 || data[11] != 0) {
    return ParseError::cBadConfigReservedBytes;
  }

  ConfigWrite decoded;
  decoded.address = readBigEndian16(data + 6);
  decoded.byteStrobe = data[8];
  decoded.value = readBigEndian32(data + 12);
  output = decoded;
  return ParseError::cNone;
}

ParseError decodeConfigReadResponse(const uint8_t* data, size_t size, ConfigReadPacketHeader& output) {
  if (data == nullptr) {
    return ParseError::cInvalidArgument;
  }

  if (size < cConfigPacketBytes) {
    return ParseError::cPacketTooShort;
  }

  if (size != cConfigPacketBytes) {
    return ParseError::cBadConfigLength;
  }

  if (data[0] != cConfigPacketMagic[0] || data[1] != cConfigPacketMagic[1] || data[2] != cConfigPacketMagic[2] || data[3] != cConfigPacketMagic[3]) {
    return ParseError::cBadMagic;
  }

  if (data[4] != cConfigProtocolVersion) {
    return ParseError::cBadConfigVersion;
  }

  if (data[5] != cConfigReadResponse) {
    return ParseError::cBadConfigCommand;
  }

  output.address = readBigEndian16(&data[6]);
  output.status = data[8];
  output.requestId = readBigEndian24(&data[9]);
  output.value = readBigEndian32(&data[12]);

  return ParseError::cNone;
}

std::array<uint8_t, cConfigPacketBytes> encodeConfigRead(uint16_t address, uint32_t requestId) {
  std::array<uint8_t, cConfigPacketBytes> packet = {};

  packet[0] = cConfigPacketMagic[0];
  packet[1] = cConfigPacketMagic[1];
  packet[2] = cConfigPacketMagic[2];
  packet[3] = cConfigPacketMagic[3];
  packet[4] = cConfigProtocolVersion;
  packet[5] = cConfigReadCommand;
  writeBigEndian16(packet.data() + 6, address);
  packet[8] = 0;
  writeBigEndian24(packet.data() + 9, requestId);
  writeBigEndian16(packet.data() + 12, 0);
  return packet;
}

} // namespace FpgaDemod
