# OpenXPA125B CAT protocol

Valid for firmware 1.1.0. From 1.0.0 on, existing commands keep their meaning in all 1.x versions. New
commands, new `ST` bits and new `TU` states can be added, so ignore the ones you do not know.

Port: rear 3.5 mm "CI-V" jack (USART3, PB10 TX / PB11 RX, 3.3 V TTL).
**115200 baud, 8N1** (baud rate in `CAT_BAUD`, `include/config.h`). Stock uses 4800 on this jack; the bootloader's XMODEM update keeps its own rate.
The vendor bootloader uses the same jack for XMODEM updates.

The amplifier never sends anything unprompted. The stock FT-817 radio polling on this jack
is not part of this firmware.

## Framing

Kenwood-style ASCII. Each command is two letters plus an optional parameter, terminated by `;`.
CR or LF also work as terminators. Letters are case-insensitive, and spaces are ignored.

| Form | Meaning | Reply |
|---|---|---|
| `XX;` | read | `XX<value>;` |
| `XX<p>;` | set | `XX<new value>;` |

Errors:

| Reply | Meaning |
|---|---|
| `?;` | unknown command, syntax error, or a line longer than 32 characters |
| `E1;` | parameter out of range |
| `E2;` | not available |
| `E3;` | busy: the change is not allowed during TX or while a tune runs (the front keys behave the same way in stock) |

Settings changed over CAT are stored in the EEPROM exactly like a key press, in the stock layout.

## Commands

| Cmd | Set | Read reply | Meaning |
|---|---|---|---|
| `ID` | | `IDOpenXPA125B;` | identify |
| `FV` | | `FV1.1.0;` | firmware version |
| `UP` | `UP1`, then `UP<token>` | `UP1;` | **firmware update, two stages.** `UP1` arms and replies `UP<token>;` (a random number 1000..9999); the display shows "FW UPDATE ARMED". Sending `UP<token>;` within 5 s replies `UP2;` and starts the vendor bootloader's update mode, as if PA + BAND were held at power-on and UPDATE pressed: the application is erased and the bootloader waits for the `.xgf` over XMODEM-1K at 115200 on this jack. After `UP2;` the jack talks to the bootloader, not CAT. A wrong token (`E1;`), any other command or the timeout disarms. `E3;` while keyed (rear PTT or `TX1`) or tuning; `E2;` if the bootloader is not the known V1.0.00 (checked by CRC-32). Read: `UP0;` not supported, `UP1;` supported, `UP<token>;` armed. See the note below. |
| `PS` | `PS0` | `PS1;` | power. `PS0` replies `PS0;`, then shuts down like the power key (PA off, 1 s, PWR_EN released). The unit cannot be switched on over CAT. |
| `OP` | `OP0`/`OP1` | `OP1;` | PA setting off/on (the "PA" key). With 1 the PA is switched in on the next PTT. |
| `PE` | | `PE1;` | PA really in line right now (PA_PEN driven) |
| `AT` | `AT0`/`AT1` | `AT1;` | ATU off/on (the "ATU" key, drives ATU_EN) |
| `TU` | `TU1` | `TU<s>;` | `TU1` starts a tune (like a long ATU press). Needs a low-power carrier (0.5 W to < 10 W) from the radio, which must start within 2 s. Read: 0 none yet, 1 OK, 2 running, 3 failed (no match ≤ 650), 4 aborted (drive ≥ 10 W), 5 no carrier (or lost for more than 0.5 s). Only a successful tune is stored; otherwise the previous match stays, or the relays go to 0 if there is none. A tune that starts leaves the ATU in line and switches the ATU setting (`AT`) on. |
| `TR` | | `TR<s>,<metric>,<hhhhhh>;` | last tune: state as in `TU`, final bridge metric (lower is better, ≤ 650 = success), stored ATU word for the current band (000000 = no memory) |
| `AM` | `AM<bb>,<t>,<lll>,<ccc>` | `AM05,1,018,007;` | **ATU memory by hand**: set and store the ATU relays of band `bb` (numbers as in `BN`). `AM;` reads the band in use, `AM<bb>;` any band, `AM<bb>,-;` erases it. See [below](#setting-the-atu-by-hand-am). |
| `AP` | `AP<bb>,<t>,<lll>,<ccc>` | `AP05,-;` | **live ATU setting** (from 1.1.0): switches the ATU relays like `AM`, but stores nothing. Only for the band in use. `AP<bb>,-;` goes back to the stored match. Read: the live setting, or `AP<bb>,-;` if there is none. See [below](#trying-settings-without-storing-ap). |
| `BM` | `BM0`/`BM1` | `BM1;` | band mode: **1 = AUTO** (band voltage from the radio), **0 = MANUAL** (keys/CAT). Same coding as the stock EEPROM. |
| `BN` | `BN00`..`BN10` | `BN05;` | band in use: 00 = 160 m, 01 = 80, 02 = 60, 03 = 40, 04 = 30, 05 = 20, 06 = 17, 07 = 15, 08 = 12, 09 = 10, 10 = 6 m. Setting a band switches to MANUAL. |
| `AL` | | `AL<n>;` | ALC output, DAC counts (2730 = no reduction, as in stock) |
| `SI` | | `SI<n>;` | input SWR ×100 |
| `SO` | | `SO<n>;` | output SWR ×100 |
| `PI` | | `PI<n>;` | input power, 0.1 W |
| `PO` | | `PO<n>;` | output power, 0.1 W |
| `TP` | | `TP<n>;` | heatsink temperature, 0.1 °C |
| `CU` | | `CU<n>;` | PA current, 0.01 A |
| `VO` | | `VO<n>;` | supply voltage, 0.01 V |
| `MT` | | `MT<al>,<si>,<so>,<pi>,<po>,<tp>,<cu>,<vo>;` | all meters in one reply |
| `ST` | | `ST<hhhh>;` | fault and warning flags (hex), see below |
| `TX` | `TX0`/`TX1` | `TX1;` | key the amplifier over CAT, like the rear PTT input. `TX1` keys and must be **repeated before the timeout (`TO`) runs out**, otherwise the amp drops back to RX by itself. `TX0` releases at once. Rear PTT and CAT keying are OR-ed: either one keys the amp. All protections apply as with the PTT pin. This only switches the amplifier: the radio still has to transmit. Read gives the CAT keying state. |
| `TO` | `TO1`..`TO600` | `TO010;` | CAT keying timeout in seconds, default 10. Stored in EEPROM (0x010, an address stock does not use). |
| `BL` | `BL0`/`BL1` | `BL1;` | LCD backlight off/on (LCD_BL on PB3; no dimming). Stored in EEPROM (0x014, an address stock does not use); default on. When off, only `BL1` turns it back on. |
| `FP` | | `FP<d>,<ccr>;` | fan PWM output (PA9, TIM1 CH2) as set by the stock fan curve, also without a fan (the amplifier comes without one): duty in 0.1 % (0..1000) and the raw compare value (0..5000). Example `FP350,1750;` = 35 %. Read only. |
| `FR` | | `FR<rpm>,<p>;` | fan tachometer (PC9, FAN_SPEED1): speed in RPM assuming 2 pulses per revolution, and tacho pulses per second ×10. Updated about once per second. `FR0,0;` = no fan fitted, fan stopped or no tacho signal. Not tested with a fan yet. Read only. |
| `PT` | | `PT0;` / `PT1;` | amplifier keyed (debounced rear PTT or CAT `TX1`) |
| `RA` | | `RA<n0>,…,<n11>;` | raw ADC counts, 12 ranks in stock order (debug/calibration) |
| `RL` | | `RL<hhhhhh>;` | relay shift register word as last sent (debug) |

Meters use the stock conversions. Power and SWR readings are peak-held like on the stock display.

### Fault flags (`ST`)

Bits 0, 1, 3, 4, 5 and 6 are the stock protection trips: the PA is taken out of line at once and
the flag stays set until PTT is released (stock behaviour). Bits 2 and 7 are warnings only, at the
limits where the stock display highlights a value. Bit 8 is an OpenXPA125B addition and also a trip.

| Bit | Value | Flag |
|---|---|---|
| 0 | 0x0001 | high reverse power |
| 1 | 0x0002 | high SWR |
| 2 | 0x0004 | high power, Pout > 110 W (warning) |
| 3 | 0x0008 | over current |
| 4 | 0x0010 | low efficiency |
| 5 | 0x0020 | ALC out of control |
| 6 | 0x0040 | over driving |
| 7 | 0x0080 | over temperature, > 70 °C (warning) |
| 8 | 0x0100 | control loop or measurement stopped (trip) |

### `RA` rank order

0 PA0 (n.c.), 1 BAND_VOLT, 2 PIN_FWD, 3 PIN_REV, 4 PA_ISEN, 5 PA6 (n.c.), 6 PA7 (n.c.),
7 PA_TEMP, 8 PO_REV, 9 PO_FWD, 10 ATU_G, 11 VOLT_IN. VREF+ is 3.000 V, so one count is 0.732 mV.

### Setting the ATU by hand (`AM`)

`AM<bb>,<t>,<l>,<c>;` stores a match for band `bb` in the same EEPROM memory the tuner uses, so it
is used from then on, survives power-off and also works with the stock firmware. If `bb` is the band
in use, the relays switch at once. The next successful tune (`TU1` or a long ATU press) overwrites it.

| Field | Range | Meaning |
|---|---|---|
| `t` | 0, 1 | network type: 0 = capacitors on the amplifier side, 1 = on the antenna side |
| `l` | 0..255 | inductors, bit n = relay RLY_Ln (coils L7..L12, L14, L13 for n = 0..7). 0 = none in line. The schematic gives no coil values |
| `c` | 0..255 | capacitors, bit n = relay RLY_Cn: 10, 22, 39, 82, 164, 328, 656, 1312 pF. So C ≈ `c` × 10 pF |

A band without a stored match reads `AM<bb>,-;`. Any reply can be sent back unchanged to restore it.
On such a band all ATU relays are released (straight through), and every TX with the ATU on tries a tune
until one succeeds. Without a carrier of at least 0.5 W, for example in SSB before you speak, the tune is
skipped after 0.3 s and the PA then switches in as usual. To use a band without tuning, store
`AM<bb>,0,000,000;`. A stored match is never retuned automatically, whatever the SWR.

Errors: `E1;` value out of range, `E2;` EEPROM error, `E3;` a tune is running, or the amp is keyed with
the PA setting on or with 10 W drive or more. The relays are never switched under PA power.

`AM` does not switch the ATU itself on; use `AT1`.

To find a match by hand, with the radio at 1 to 5 W:

1. `OP0;` (PA off), `AT1;` (ATU on), select the band, and store a start value, for example `AM05,0,000,000;`.
2. Key the amp (rear PTT, or `TX1;` repeated within the `TO` time) and transmit a carrier.
3. Change `l`, `c` and `t` with `AP` (before 1.1.0: `AM`), wait about 2 s, and read `SO;`, the SWR at the
   tuner input (needs about 1 W). Repeat until it is lowest, then store it with `AM`. Each `AM` writes the
   EEPROM, so do not use it to sweep all values.
4. Unkey, `OP1;`, and check `SO;` again with the PA on, starting with low drive.

All relays can be set on every band. The tuner itself uses fewer on the higher bands: on 20 m `l` bits 1..5 and
`c` bits 0..4, on 15 m `l` bits 1..4 and `c` bits 0..4, on 60, 30, 17, 12, 10 and 6 m `l` bits 1..4 and
`c` bits 0..3. A bad setting gives a high SWR to the PA, so always check at low power first.

### Trying settings without storing (`AP`)

`AP<bb>,<t>,<l>,<c>;` (from firmware 1.1.0) switches the ATU relays at once and writes nothing to the EEPROM. The
fields are the same as for `AM`, and `AM;` still reads the stored match. The live setting is used instead of the
stored match, also when the amp is keyed again, and a band without a stored match is not tuned at PTT while it is active.
It ends, and the stored match is used again, when

* `AP<bb>,-;` is sent,
* the band changes, or the amplifier is switched off,
* `AM` stores or erases the match of this band,
* a tune finds its carrier and starts to search. A tune that ends with state 4 or 5 keeps the live setting.

There is no timeout. The ATU has to be on (`AT1`) for the setting to have an effect.

Errors: `E1;` value out of range or `bb` is not the band in use, `E3;` in the same cases as `AM`. That also applies to
`AP<bb>,-;` if there is a live setting to end. Older firmware answers `?;`.

### Firmware update over CAT (`UP`)

1. Send `UP1;`. The reply is `UP<token>;`, for example `UP4821;`, and the display shows
   "FW UPDATE ARMED".
2. Within 5 seconds send the token back, `UP4821;`, with no other command in between. The reply is
   `UP2;`, and the display shows "Erasing Flash..", then "Waiting Connect..".
3. Send the `.xgf` with XMODEM-1K (115200 8N1), exactly as in the vendor update procedure.
4. The bootloader starts the new firmware when the transfer is complete.

The application is erased as soon as the bootloader takes over, so the unit needs a successful
upload, just like a normal vendor update. If it is switched off before that, the bootloader finds no
application and hangs with the power latched on: unplug the DC supply, then do the normal update
(hold PA + BAND while switching on, press PA = UPDATE).

How it works: the bootloader has no software trigger (it only checks the keys at power-on), so
OpenXPA125B writes a marker to RAM above its own 32 KiB, puts its peripherals back to the reset state and
starts the bootloader from its reset vector. There is no hardware reset, because that would let the power
hold (PWR_EN) float and switch the unit off. The bootloader boots normally and
starts OpenXPA125B, whose reset code finds the marker before touching any RAM and continues in the
bootloader's own update routine. Details in `src/bootjump.c`.
