#include "usrp_config_access.h"

#include <chrono>
#include <stdexcept>
#include <thread>
#include <uhd/types/wb_iface.hpp>
#include <utility>

namespace SatDumpFpgaDemod {

UsrpConfigAccess::UsrpConfigAccess(std::shared_ptr<uhd::wb_iface> userSettings) : mUserSettings(std::move(userSettings)) {
  if (!mUserSettings) {
    throw std::runtime_error("USRP did not expose FPGA user registers");
  }
}

void UsrpConfigAccess::write(const FpgaDemod::ConfigWrite& write) {
  const std::lock_guard lock(mMutex);
  writeUnlocked(write);
}

void UsrpConfigAccess::writeUnlocked(const FpgaDemod::ConfigWrite& write) {
  if (write.byteStrobe != 0x0F) {
    throw std::invalid_argument("USRP FPGA requires a full-word register write");
  }
  mUserSettings->poke32(0x00, write.address);
  mUserSettings->poke32(0x04, write.value);
}

void UsrpConfigAccess::writeVerified(const FpgaDemod::ConfigWrite& write) {
  using FpgaDemod::RegisterAddress;
  switch (static_cast<RegisterAddress>(write.address)) {
    case RegisterAddress::cControlSet:
    case RegisterAddress::cControlClear:
    case RegisterAddress::cClearIntegrators:
    case RegisterAddress::cTimingLoadPhase:
      throw std::invalid_argument("USRP FPGA command and control alias registers require write()");
    default:
      break;
  }

  const std::lock_guard lock(mMutex);
  writeUnlocked(write);
  if (readUnlocked(write.address) != write.value) {
    throw std::runtime_error("USRP FPGA register readback did not match the write at byte offset " + std::to_string(write.address));
  }
}

uint32_t UsrpConfigAccess::read(uint16_t address) {
  const std::lock_guard lock(mMutex);
  return readUnlocked(address);
}

uint32_t UsrpConfigAccess::readUnlocked(uint16_t address) {
  constexpr uint64_t cValid = uint64_t{1} << 32;
  constexpr uint64_t cError = uint64_t{1} << 33;
  constexpr auto cReadTimeout = std::chrono::milliseconds(100);
  mUserSettings->poke32(0x08, address);

  const auto deadline = std::chrono::steady_clock::now() + cReadTimeout;
  do {
    const auto reply = mUserSettings->peek64(0x00);
    if ((reply & cValid) != 0 && static_cast<uint16_t>(reply >> 48) == address) {
      if ((reply & cError) != 0) {
        throw std::runtime_error("USRP FPGA rejected register read at byte offset " + std::to_string(address));
      }
      return static_cast<uint32_t>(reply);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while (std::chrono::steady_clock::now() < deadline);
  throw std::runtime_error("USRP FPGA register read timed out at byte offset " + std::to_string(address));
}

uint64_t UsrpConfigAccess::readRxStatus() {
  const std::lock_guard lock(mMutex);
  return mUserSettings->peek64(0x08);
}

} // namespace SatDumpFpgaDemod
