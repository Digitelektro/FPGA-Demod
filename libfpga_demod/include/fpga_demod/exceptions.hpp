// Exceptions reported by the FPGA demodulator host library.
#pragma once

#include <stdexcept>

namespace FpgaDemod {

class Exception : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class TransportException : public Exception {
public:
  using Exception::Exception;
};

class PacketTooLarge : public TransportException {
public:
  using TransportException::TransportException;
};

class ProtocolException : public Exception {
public:
  using Exception::Exception;
};

} // namespace FpgaDemod
