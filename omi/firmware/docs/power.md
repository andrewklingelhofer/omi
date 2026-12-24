# CV1 power use

What keeps the pendant awake, what the firmware does about it, and how to
measure it. Nothing here has been measured on a pendant yet: figures are from
the datasheet, the schematic or an emulator, as marked.

## Who keeps the high-frequency clock on

In silence the mic drops into T5838 hardware AAD and the chip should idle at a
few microamps plus Bluetooth. Anything that holds the high-frequency clock
undoes most of that, so check this list first when idle current looks high.

| Holder | When | Handling |
| --- | --- | --- |
| UARTE receiver | Always, once the console starts | Off: `disable-rx` in `app.overlay`. Datasheet: 645 uA for an idle receiver. Console output still works |
| LED PWM | Whenever an LED is dimmed (default 50%) | 50 ms flash every `CONFIG_OMI_LED_DOZE_PERIOD_S` while the mic sleeps |
| PDM | While recording | Stops in AAD sleep |

The LEDs add their own current: D2 and D7 each have a 2.2 kOhm resistor on red
and blue from 3.3 V. At the default 50% that is very roughly 0.2 mA for blue
and 0.6 mA for red, assuming typical forward voltages.

The clock is on anyway while recording, so these two changes help mostly in
silence.

## Other work

| Work | Handling |
| --- | --- |
| Opus encoding, every 20 ms | Built with `-O2`: 325 k instructions per frame against 356 k with `-Os`, same output bytes (QEMU Cortex-M33, 8 s of synthetic speech, so not a cycle count). Uses 68 bytes more stack |
| Encoding while muted | Skipped. The transport dropped the result anyway |
| Advertising with no phone | 100-150 ms for `CONFIG_OMI_ADV_FAST_WINDOW_S`, then `CONFIG_OMI_ADV_SLOW_INTERVAL_MS` |
| Button | GPIO edge starts the 25 Hz sampling; one check a second when idle |
| BLE audio thread | Wakes every 5 s when idle, 200 ms while a partial record waits |

Each advertising restart (shortly after a disconnect, and at the switch to
slow) has a gap of a few milliseconds in which a connecting phone can be
dropped once; the retry recovers in about a second. When testing on hardware,
watch for the host log line "No pending conn".

## Measuring

Power the pendant from a power analyser (for example a Nordic PPK2 in source
mode at 3.8 V) in place of the battery, off the charger. Compare the same
state on both builds, for at least five minutes each:

1. Connected, quiet room, more than 15 s after the last sound (AAD sleep).
2. Disconnected, quiet room, more than 75 s after the disconnect.
3. Connected, speech playing (recording).
4. Connected, muted, speech playing.

Then check for regressions: the phone reconnects after several minutes out of
range, single, double and long presses work, and a five-minute recording has
no dropped packets in the diagnostics.
