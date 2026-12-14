// Helpers for the FPGA's packed diagnostic-symbol and decoder-bit output.
#pragma once

#include <cstdint>

#include "fpga_demod/protocol.hpp"

namespace FpgaDemod {

constexpr uint8_t cDemodOutputDiagnosticMask = 0xFCU;
constexpr uint8_t cDemodOutputValidMask = 0x02U;
constexpr uint8_t cDemodOutputBitMask = 0x01U;

struct DemodOutputSample {
  IqSample diagnosticSymbol;
  bool lane0Valid = false;
  bool lane0Bit = false;
  bool lane1Valid = false;
  bool lane1Bit = false;
};

// The decoded-data tap stores the six most-significant symbol bits in each component.
// I[1:0] carry lane 0 valid/data and Q[1:0] carry lane 1 valid/data.
constexpr DemodOutputSample unpackDemodOutputSample(IqSample sample) noexcept {
  const uint8_t rawI = static_cast<uint8_t>(sample.real());
  const uint8_t rawQ = static_cast<uint8_t>(sample.imag());

  return {
    {
      static_cast<int8_t>(rawI & cDemodOutputDiagnosticMask),
      static_cast<int8_t>(rawQ & cDemodOutputDiagnosticMask),
    },
    (rawI & cDemodOutputValidMask) != 0,
    (rawI & cDemodOutputBitMask) != 0,
    (rawQ & cDemodOutputValidMask) != 0,
    (rawQ & cDemodOutputBitMask) != 0,
  };
}

} // namespace FpgaDemod
