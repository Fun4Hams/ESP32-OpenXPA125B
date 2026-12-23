# Setting the tuner by hand

The amplifier stores one tuner setting per band. From OpenXPA125B 0.3.3 on, the *Tuner* panel on each amplifier
card shows the setting of the band in use and lets you change it (CAT command `AM`).

![Tuner panel](images/web-tuner.png)

* **Signal path:** PA output, coils in series, capacitors to ground, antenna. The capacitors sit either at the PA
  output (network type 0) or at the antenna output (type 1).
* **L and C:** 0 to 255 each, one bit per relay. Use the slider, − / + or the buttons of the single parts.
* **Impedance:** the antenna impedance R ± jX that this setting brings to 50 Ω, the SWR such an antenna has
  without the tuner, and what the tuner compensates. It is calculated for the frequency of the radio the amp
  follows, or for the middle of the band.
* **Store and use** sends the setting to the amplifier, which stores it for this band and switches the relays at
  once. Before that, nothing changes in the amplifier. **Erase** removes the band's setting: with the ATU on, the
  amplifier then tries to tune at the next transmission.

The amplifier refuses a change (`E3`) while it tunes, while it is keyed with the PA on, or with 10 W drive or more.

To find a match: switch the PA off and the ATU on, transmit a carrier of 1 to 5 W, change L, C and the capacitor
side, store, wait about 2 s and read *SWR out*. Switch the PA on only when it is low, and start with low drive.
A bad setting gives the PA a high SWR.

## How exact are the values?

The capacitors (10, 22, 39, 82, 164, 328, 656, 1312 pF) are from the amplifier's schematic. **The coil values are
estimates**, because the schematic gives none:

| Relay | L0 | L1 | L2 | L3 | L4 | L5 | L6 | L7 |
|---|---|---|---|---|---|---|---|---|
| Coil | L7 | L8 | L9 | L10 | L11 | L12 | L14 | L13 |
| Estimate | 50 nH | 100 nH | 200 nH | 400 nH | 800 nH | 1.6 µH | 3.2 µH | 6.4 µH |

They rest on three things:

* The capacitors double from step to step, so the coils are assumed to do the same. On the assembly drawing the
  coils do get larger in this order.
* The manual gives a tuning range of 14 to 500 Ω. For 500 Ω at 1.8 MHz the network needs 13.3 µH; steps
  from 50 nH add up to 12.75 µH.
* On 40 m, coil relay L3 with 164 pF on the PA side turned a 50 Ω dummy load into an SWR of 1.14. The calculation gives
  1.14 with 400 nH; about 320 to 410 nH would fit the reading.

Only the 400 nH coil is backed by a measurement, and by a single one. The calculation also leaves out losses and the
stray inductance and capacitance of relays and wiring, which matter most on 10 m and 6 m. Use the impedance as a guide and
*SWR out* as the measure.

If you have measured the coils, put the values into `ATU` in `web/index.html` and rebuild.
