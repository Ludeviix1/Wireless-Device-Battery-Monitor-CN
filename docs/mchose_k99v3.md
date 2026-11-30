# MCHOSE K99 V3 (and the GLW keyboard family) on the 3837:3033 receiver

## Scope and hardware validation

This driver covers MCHOSE keyboards that answer the GLW `55`/`AA` protocol on
the 2.4 GHz receiver `3837:3033` (product string `MCHOSE K99 V3 2.4G`). M HUB's
`cardList.json` puts the G75 V2, G87 V2, K87S and K99 V3 on this same receiver
PID. The mice on vendor id `3837` use other protocols (`src/drivers/mchose.cpp`,
`mchose_g3.cpp`, `mchose_modern.cpp`) and are deliberately left to their own
drivers, so the product string is checked before probing.

Tested on Windows 11 with a Keychron-free setup: one `3837:3033` receiver, one
K99 V3 paired to it.

```
MCHOSE K99 V3 2.4G  [2.4 GHz receiver]  95%  (mchose-glw:3033)
```

The frame carried 95 while M HUB showed 100, and 92 while M HUB showed 90. That
is not a mismatch in the driver: M HUB buckets the level to 10 % steps
(`BATTERY_RANGE_TO_LEVEL` in its web bundle: `0-14` → 10, `15-24` → 20, …,
`85-94` → 90, `95-100` → 100). The frame itself carries the exact percentage, so
this driver reports it unchanged. Charging was reported correctly with the cable
plugged in (bit 7 set) and unplugged (bit 7 clear).

## Collections

The receiver exposes nine HID collections across six interfaces. Only the
keyboard collection answers:

| Collection | Reports | Answers the GLW frames |
|---|---|---|
| `0001:0000` | 65-byte in / 65-byte out | **yes** |
| `FF31:0074` | 65-byte in / 65-byte out | no, silent on every frame |
| `FF60:0061`, `008C:0001`, `FFC1:0001` and the rest | — | no, silent or `CreateFile` fails |

`FF31:0074` looks like the natural vendor channel and is what the AULA-style
keyboards use, but the K99 V3 never answers there; the AULA/BY-style 20-byte
request (`13 4A …`) is ignored as well. Matching is therefore exact: vendor id,
product id, usage page `0001`, usage `0000`, at least 65-byte input and output
reports, and the product string must contain `MCHOSE`.

## Protocol

Both exchanges are one unnumbered 64-byte report. The report ID byte `0x00` is
the first byte on the wire and is dropped by `HidDev::Read`:

```
request:  00 | 55 cmd 00 sum len offLo offHi 00 00 ...
reply:    00 | AA cmd 00 sum len offLo offHi data...
```

* `sum` is the low byte of the running total of payload bytes 5..63, padding
  included. The driver does not verify it on replies.
* `len` is the number of bytes the receiver returns from `offset`; both blocks
  are read whole, `len` = 56, `offset` = 0.
* `cmd` `0x04` reads the base block (confirms that the keyboard speaks GLW),
  `cmd` `0x05` reads the active profile block.
* In the profile block, `data[33]` holds the level in its low 7 bits and the
  charging flag in bit 7.
* `data[10]` stays at `0x64` whatever the charge is. Reading it shows a
  permanent 100 %; it is a fixed reference value, not the level.

A captured profile reply on the K99 V3 at 95 %, cable unplugged:

```
AA 05 00 38 38 00 00 ... 5F ...
                          ^ data[33] = 0x5F = 95, bit 7 clear
```

## Timeouts

Both exchanges share one absolute deadline (`kDeadlineMs` = 1200 ms). An awake
keyboard answers each block in well under 100 ms. A sleeping keyboard is not
answered at all — not even by `cmd 04` — and starts answering again on the next
key press, so a timeout means "asleep", not "unsupported". The single deadline
keeps the cost of an idle receiver around one second, inside the 4-second limit
in `CONTRIBUTING.md`.

`graceSec` is 1800 s: the receiver stops relaying while the keyboard sleeps, and
the last reading is kept instead of dropping the keyboard from the list.

## Where the protocol comes from

The bytes come from a USBPcap trace of M HUB (the vendor's web driver, served
from `www.mchose.com.cn`) talking to the same receiver, plus the corresponding
decoder in that bundle. The trace showed all writes as `SET_REPORT` on the
control pipe: the collections have no interrupt OUT pipe, so `WriteFile` fails
there with `ERROR_INVALID_PARAMETER` and only `HidD_SetOutputReport` works. The
third-party note `myfinder-device-battery`, `engine/upstream-protocols.md`,
documents the same layout for the G87 V2, which is how the `data[33]` position
was cross-checked before it was confirmed on the K99 V3.

## Limitations

* The displayed name is the receiver's product string, so it reads
  `MCHOSE K99 V3 2.4G` rather than the paired model name. The receiver does not
  return the model of the paired keyboard: the slot query on `008C:0001`
  (`B2` write / `B1` read) stays silent on this setup, so no mapping is applied.
* Only the receiver is matched. The same keyboard over Bluetooth is covered by
  the generic Bluetooth path when Windows exposes its battery.
* If M HUB holds the collection exclusively, the open fails and the keyboard is
  skipped for that poll instead of being retried forever.
