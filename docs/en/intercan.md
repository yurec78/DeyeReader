# InterCAN cheat sheet

Bus **250 kbps**. Low bits of std IDs encode pack address.  
Full address table: [../ref/InterCAN_parameters_address_table.xlsx](../ref/InterCAN_parameters_address_table.xlsx).

## Pack addressing

- Single pack (typical Pro-B): often **0x151** → Pack1.
- Two packs: **0x151+0x152** or **0x150+0x151**.
- Learn 0/1 vs 1/2 scheme **only from base `0x150`** frames (U/SOC). Frame `0x110` carries addr=0 and **must not** flip the scheme (otherwise Pack1 disappears).

## Standard IDs (decoded by firmware)

| Base | Data |
|------|------|
| `0x110` | MOS flags (byte 7) |
| `0x150` | U (÷10), I (÷10, sign inverted for UI), SOC/SOH (÷10) |
| `0x200` | cell max/min (mV→V), temp max/min |
| `0x250` | MOS/heat temp, max charge/discharge A |
| `0x400` | mode, fault, cycles, balance bits |
| `0x500` | FW ASCII |
| `0x550` | charged / discharged kWh |
| `0x600` / `0x650` | HW / SN ASCII |
| `0x700` / `0x750` | protection counters |

### Current sign

Raw InterCAN: **− = charge**, **+ = discharge**.  
UI/MQTT invert: **+ = charge**, **− = discharge**.

**Pack I** is that pack’s shunt. **NPB I** is charger current (bank). In parallel they need not match (e.g. 13 A pack vs 18 A NPB).

## Extended IDs — cells

Wake (TX from ESP; does not change BMS settings):

- ID: `0x18A2FF80` (EFF)
- 1-byte payloads in sequence: `0x00` … `0x03`

Voltage groups (4 cells each):

| Group | Cells | Typical IDs (pack suffix n) |
|-------|-------|-------------------------------|
| 0 | C01–C04 | `0x0400800n` / `0x0800800n` |
| 1 | C05–C08 | `0x0401800n` / `0x0801800n` (+ low=0 / FE/FF variants) |
| 2 | C09–C12 | `0x0402800n` / `0x0802800n` |
| 3 | C13–C16 | `0x0403800n` / `0x0803800n` |

Do **not** treat mid=`01xx` (e.g. `08010102`) as voltages — service frame.

Hi/Lo cell: `0x0209800n` / `0x0609800n`.

Slave (Pack2) often sends cells only after wake; std frames are master-only.

## Heat temp

If the sensor is missing (≈ −40 °C), UI shows `n/a`.
