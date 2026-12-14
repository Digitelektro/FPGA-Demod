// Transport-independent complex sample streaming interfaces.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "fpga_demod/protocol.hpp"

namespace FpgaDemod {

struct IqSequenceDiscontinuity {
  uint32_t expectedSequence = 0;
  uint32_t receivedSequence = 0;
};

struct IqReadResult {
  size_t sampleCount = 0;
  uint64_t firstSampleIndex = 0;
  std::optional<IqSequenceDiscontinuity> sequenceDiscontinuity;
};

class IqSink {
public:
  virtual ~IqSink() = default;

  IqSink(const IqSink&) = delete;
  IqSink& operator=(const IqSink&) = delete;
  IqSink(IqSink&&) = delete;
  IqSink& operator=(IqSink&&) = delete;

  virtual void write(const IqSample* samples, size_t sampleCount, uint64_t firstSampleIndex) = 0;
  virtual void flush() = 0;

protected:
  IqSink() = default;
};

class IqSource {
public:
  virtual ~IqSource() = default;

  IqSource(const IqSource&) = delete;
  IqSource& operator=(const IqSource&) = delete;
  IqSource(IqSource&&) = delete;
  IqSource& operator=(IqSource&&) = delete;

  // Read at most capacity samples and return as soon as samples are
  // available. A timeout before any samples are available returns
  // std::nullopt; other failures throw.
  virtual std::optional<IqReadResult> read(IqSample* samples, size_t capacity) = 0;

protected:
  IqSource() = default;
};

} // namespace FpgaDemod
