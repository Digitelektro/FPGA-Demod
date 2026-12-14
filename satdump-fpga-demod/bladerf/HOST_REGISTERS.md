# Host access to the bladeRF micro demodulator

This register map applies to the bladeRF 2.0 micro `demod` FPGA revision with the Wishbone configuration path connected. Use a libbladeRF build that exports `bladerf_wishbone_master_read()` and `bladerf_wishbone_master_write()`. Load the matching FPGA image before making register accesses. The demodulator and its Wishbone adapter run on the FPGA's 80 MHz `sys_clock`.

## Addressing and return values

- Pass the **32-bit aligned byte offset** from the tables below as `addr`. Pass `0x003C` for the modulation register. Nios adds its peripheral base and the FPGA converts the internal Wishbone word address back to a byte offset.
- Each transaction transfers one 32-bit value. Use the field widths in the register map and write zero to reserved bits. The normal 32-bit API calls already enable all four byte lanes.
- Check the return value of every access. Zero means the transaction completed. For a negative status, log the operation, offset, and `bladerf_strerror(status)`. The current bridge returns zero on unmapped reads and acknowledges ignored writes, so a successful call or a zero read by itself does not identify a valid register or FPGA image.
- Signed fields use two's complement in their low bits. Readback is **zero-extended**. For example, a 12-bit coefficient of `-1` reads back as `0x00000FFF`. Compare the encoded field or sign-extend it in the application.
- Serialize a complete configuration or coefficient upload per device. The individual libbladeRF calls are thread-safe, but a sequence of calls can interleave with another thread's sequence.

| Byte offset | Access | Field | Meaning |
| --- | --- | --- | --- |
| `0x0000` | R/W | `[6:0]` | Replace the control bits below |
| `0x0004` | Command | `[1:0]` | Write bit 0 to clear the Costas integrator and bit 1 to clear the timing integrator |
| `0x0008` | R/W | `[6:0]` | Set the control bits written as 1. Reads return the current control word |
| `0x000C` | R/W | `[6:0]` | Clear the control bits written as 1. Reads return the current control word |
| `0x0010` | R/W | Signed 24-bit | Costas nominal phase increment |
| `0x0014` | R/W | Signed 16-bit | Costas proportional gain |
| `0x0018` | R/W | Signed 16-bit | Costas integral gain |
| `0x001C` | R/W | Unsigned 23-bit | Costas frequency deviation limit |
| `0x0020` | R/W | Unsigned 24-bit | Timing NCO nominal step |
| `0x0024` | R/W | Signed 16-bit | Timing proportional gain |
| `0x0028` | R/W | Signed 16-bit | Timing integral gain |
| `0x002C` | R/W | Unsigned 24-bit | Timing step deviation limit |
| `0x0030` | R/W | `[2:0]` | RX2 output selection. `1` selects recovered symbols and `2` embeds CCSDS decoder output |
| `0x0034` | R/W | Unsigned 24-bit | Timing NCO initial phase |
| `0x0038` | Command | `[0]` | Write `1` to load the phase from `0x0034` |
| `0x003C` | R/W | `[1:0]` | `0` BPSK, `1` QPSK, `2` OQPSK. Use these three values |
| `0x0040` | R/W | Unsigned 19-bit | Nominal samples per symbol scaled by 65536 |
| `0x0044` | R/W | `[0]` | Viterbi code rate. `0` selects rate 1/2 and `1` selects rate 3/4 |
| `0x0048` | R/W | `[0]` | RRC coefficients ready. Set after a complete upload |
| `0x1000`–`0x1FFC` | R/W | Signed 12-bit | RRC coefficient slots, with a four-byte stride |

Command registers read zero. The reset modulation is QPSK. The tap register resets to `0`, which uses the recovered-symbol stream on the bladeRF micro.

### Control bits

| Bit | Meaning when set |
| --- | --- |
| 0 | Enable AGC |
| 1 | Enable the Costas mixer |
| 2 | Enable the Costas loop |
| 3 | Enable the timing loop |
| 4 | Invert the timing error |
| 5 | Enable the FIR |
| 6 | Enable the DC blocker |

All seven control bits default to `1` in the current image. Use `CONTROL_SET` and `CONTROL_CLEAR` to change individual bits without a host read-modify-write.

## Reading the interleaved RX stream

Configure `RX_MUX_NORMAL` with `BLADERF_RX_X2` and `BLADERF_FORMAT_SC8_Q7`. Enable both logical RX channels for the X2 layout. Physical RX 1 (`BLADERF_CHANNEL_RX(0)`) supplies both the raw samples and the demodulator input. The second logical channel carries recovered symbols and has no RF input requirement.

Each raw sample produces one four-byte frame. Read the fields in this order as signed `int8_t` values:

| Byte | Field |
| --- | --- |
| 0 | Raw I from physical RX 1 |
| 1 | Raw Q from physical RX 1 |
| 2 | Recovered symbol I or marker I |
| 3 | Recovered symbol Q or marker Q |

The pair `(-128, -128)` (`0x80, 0x80`) in bytes 2 and 3 means no new symbol. Compare both bytes on the symbol lane. RX1 raw samples use the upper eight bits of the signed 12-bit ADC values. Both RX2 taps use the demodulator's arithmetic right shift by two bits followed by signed 8-bit saturation. In tap 1, a symbol that quantizes to the marker pair is sent as `(-127, -128)`.

The FPGA consumes up to one recovered symbol from its FIFO per frame. The raw sample in a frame defines the transport cadence. A recovered symbol in the same frame can come from earlier raw samples because of demodulator and FIFO latency. In `BLADERF_RX_X1` with SC8, enabling only the first logical channel gives raw samples. The previous single-channel `BLADERF_FORMAT_SC16_Q11` symbol stream is also available.

### Decoded-data tap

Tap 2 keeps the same four-byte frame. RX2 adds the decoded bits and their valid flags to the recovered symbol.

| Frame byte | Bits 7–2 | Bit 1 | Bit 0 |
| --- | --- | --- | --- |
| 2 | Diagnostic I | Lane 0 valid | Lane 0 bit |
| 3 | Diagnostic Q | Lane 1 valid | Lane 1 bit |

Use each bit when its valid flag is set. Rate 1/2 uses lane 0 and rate 3/4 uses both lanes. The FPGA remaps a real `0x80, 0x80` pair to `0x84, 0x80` to reserve the no-symbol marker and preserve the decoded-bit fields.

## Startup and coefficient upload

1. Configure the radio and enable RX0 once the demod FPGA image is loaded. A read of `0x003C` should return `1` immediately after reset if nothing else has configured it.
2. Set the modulation and any loop parameters required by the waveform. Base timing parameters on the rate of valid I/Q pairs entering the core. For input sample rate `Fs` and symbol rate `Rs`, use `round(2^24 × Rs / Fs)` at `0x0020` and `round(2^16 × Fs / Rs)` at `0x0040`. The current timing NCO clamps its step to between `2^24/4` and `7×2^24/8`, so validate the requested rate ratio before writing. The default pair `10066330` and `109227` corresponds to a ratio of 72 ksym/s to 120 ksamples/s.
3. Use a signed Q1.11 RRC table of 64 phases × 16 taps matched to the signal. Write `phase` 0–63 and `tap` 0–15 at `0x1000 + 4 × (phase × 16 + tap)`. Mask each signed coefficient to 12 bits. Coefficient readback comes from a write mirror. It verifies register transport and encoding, while a waveform test verifies the filter response.
4. Write `1` to `0x0048` only after all coefficient writes succeed. Read it back and ensure bit 5 of `0x0000` is set. Reset or any coefficient write clears the ready bit, and timing recovery stays in reset while ready is clear or the FIR is disabled. A failed upload should be retried as a complete upload before setting ready again.

The Costas DDS nominal increment is in phase counts, with `2^24` counts per turn. Its update rate is the input sample rate in OQPSK mode and the recovered symbol rate in BPSK or QPSK mode.

### C example

The following helper expects an open device with the demod image loaded and an already quantized, phase-major table. It checks every write and can optionally verify every coefficient by reading it back. The caller should report any returned error using `bladerf_strerror()`.

```c
#include <stdbool.h>
#include <stdint.h>
#include <libbladeRF.h>

int demod_load_rrc(struct bladerf *dev, const int16_t coeff[64][16],
                   bool verify)
{
    enum { CONTROL_SET = 0x0008, FIR_ENABLE = 1u << 5,
           COEFF_READY = 0x0048, COEFF_BASE = 0x1000 };
    uint32_t value;
    int status;

    for (unsigned phase = 0; phase < 64; ++phase) {
        for (unsigned tap = 0; tap < 16; ++tap) {
            if (coeff[phase][tap] < -2048 || coeff[phase][tap] > 2047)
                return BLADERF_ERR_INVAL;
        }
    }

    status = bladerf_wishbone_master_write(dev, COEFF_READY, 0);
    if (status != 0)
        return status;

    for (unsigned phase = 0; phase < 64; ++phase) {
        for (unsigned tap = 0; tap < 16; ++tap) {
            uint32_t addr = COEFF_BASE + 4u * (phase * 16u + tap);
            uint32_t encoded = (uint32_t)coeff[phase][tap] & 0xFFFu;

            status = bladerf_wishbone_master_write(dev, addr, encoded);
            if (status != 0)
                return status;
            if (verify) {
                status = bladerf_wishbone_master_read(dev, addr, &value);
                if (status != 0)
                    return status;
                if (value != encoded)
                    return BLADERF_ERR_UNEXPECTED;
            }
        }
    }

    status = bladerf_wishbone_master_write(dev, CONTROL_SET, FIR_ENABLE);
    if (status != 0)
        return status;
    status = bladerf_wishbone_master_write(dev, COEFF_READY, 1);
    if (status != 0)
        return status;
    status = bladerf_wishbone_master_read(dev, COEFF_READY, &value);
    if (status != 0)
        return status;
    return (value & 1u) ? 0 : BLADERF_ERR_UNEXPECTED;
}
```

The configuration path passed a simulation that wrote and read all 1,024 coefficients. The tested A4 fit used 66 of 66 DSP blocks and missed timing on the AD9361 RX clock. Register access and demodulation on physical hardware still need validation.

## Source references

- [Public Wishbone API](../../../../host/libraries/libbladeRF/include/libbladeRF.h)
- [Nios Wishbone access](../../platforms/common/bladerf/software/bladeRF_nios/src/devices.c)
- [Micro Wishbone bridge and RX integration](../../platforms/bladerf-micro/vhdl/bladerf-demod.vhd)
- [Demodulator register definitions](hdl/dsp/demod_config_regs.v)
- [Timing NCO](hdl/dsp/timing_nco.v) and [reciprocal scaling](hdl/dsp/timing_mu_generator.v)
