# How the QCA9377 Wi-Fi chip works

Notes from writing a firmware for the Wi-Fi half of the Qualcomm QCA9377 (hw1.1, target version `0x05020001`), connected by SDIO in a Samsung Galaxy Tab A 10.1 (2016). There is no public
data sheet. All of this was found by reading registers, by watching what the original firmware writes, and by trying things out. Where something is a guess, it says so.

If you know Linux's `ath9k`: **the MAC and the baseband are the ones of the AR9300 family**, at the addresses of `ath9k` plus `0x10000`. `reg.h` and `ar9003_phy.h` of that driver are
the best documentation there is. The host interface is the one of `ath10k`.

Contents: [the processor](#the-processor) · [memory map](#memory-map) · [starting](#starting) · [mailboxes](#mailboxes-the-way-to-the-host) · [host protocol](#host-protocol) ·
[setting up the radio](#setting-up-the-radio) · [receiving](#receiving) · [the channel is busy](#the-channel-is-busy) · [sending](#sending) · [encryption](#encryption) · [bundles](#bundles-802-11n) · [power](#transmit-power) ·
[addresses](#addresses-and-filters) · [Bluetooth](#sharing-with-bluetooth) · [traps](#traps) · [not understood](#not-understood-yet)

## The processor

- Xtensa, little endian, windowed calls, about 174 MHz (`ccount` against the microsecond clock at `0x1054`). No floating point, no cache that matters.
- **An odd address stops it.** Loads and stores of 32 bits need addresses divisible by four; a compiler that sees a cast from `uint8_t *` believes you.
- Constants come through `l32r` in absolute mode: one 256 KB window for all of them. The ROM's are at `0x980000`, ours have to be in the same window behind them. `-Wl,--no-relax` is a must.
- The firmware is not signed. It is loaded into RAM at every start, so nothing that is tried here can break the chip.
- Large parts of the original are in the ROM (`0x910000`-`0x97afff`): plain C, called through tables of pointers in RAM (`0x407e84`-`0x4085d0`), so that a firmware can replace single functions.

## Memory map

| Address | What |
|---|---|
| `0x400000`-`0x414800` | data of the ROM: tables, its stack (around `0x40ead8`), board data (pointer at `0x40a2e0`) |
| `0x400800` | "host interest": words for the host, see `targaddrs.h` of ath10k. `0x400804`: record of the last crash |
| `0x414800`-`0x450000` | free for us |
| `0x450000`-`0x498000` | 288 KB that belong either to data or to the program, see below. After the start they are the program's: writes here vanish, DMA into it too, without an error |
| `0x910000`-`0x97afff` | ROM |
| `0x980000`- | RAM for the program, first the constants of the ROM |
| `0x1000`- | clocks, resets, `0x1054`: microseconds |
| `0x5000`, `0x6000`-`0x63ff`, `0x7400` | power supply, analogue part |
| `0xf000`-`0xf2ff` | exchange with Bluetooth: "MCI", in ath9k at `0x1800` |
| `0x10000`-`0x11fff` | DMA, queues for sending |
| `0x17000` | routing of received frames to rings |
| `0x18000`-`0x188ff` | protocol part of the MAC |
| `0x19800`-`0x1a7ff` | baseband |

**Shared memory.** Nine blocks of 32 KB are seen either at the end of the program memory or at `0x450000`. The function `0x914d60` of the ROM gets the end of the program and gives what is left to the data (registers `0x824`, 6 bits, and
`0x3a064`, 3 bits). A program that ends before `0x9f0000` can have all of them.

**Pins** (0-31; the second set of registers is for 32-41):

| | 0-31 | 32-41 |
|---|---|---|
| level that we set; to set, to clear bits | `0x5000`, `0x5004`, `0x5008` | `0x500c`, `0x5010`, `0x5014` |
| driven by us; to set, to clear bits | `0x5018`, `0x501c`, `0x5020` | `0x5024`, `0x5028`, `0x502c` |
| level that is there | `0x5030` | `0x5034` |
| setting of pin n | `0x5068 + 4n`: bits 11-14 function, 5-6 resistor | |

**`0xb0c` bit 20 holds all outputs as they were**, and it is on after a reset: a pin then changes in `0x5030`, but not outside. The closed firmware clears it at its start.

| pin | |
|---|---|
| 10 | wakes the host: function 1, level low. Here it is connected to `gpa2-2` of the Exynos 7870 (`kmod/hostpin.c` shows its level at that end) |
| 20 | a light in the closed firmware (function 10, level from `0xb3c` bit 0); constantly high there |
| 4 | belongs to sharing the antenna with Bluetooth |

Reading `0x198e4`-`0x19bfc` gives echoes, reading from `0xd5c0` on blocks the window of the host until the chip is switched off.

## Starting

The boot loader in the ROM speaks BMI (`bmi.c` of ath10k). The file for the driver is a container; the part with the program consists of segments with an address each, compressed or not.
`scripts/image.py` takes one apart and puts ours in. The host first runs a small program ("otp") that puts the calibration of this very chip into the board data, see "One-time memory".

Resets, `0x1000`: bit 6 the analogue part, bit 7 the exchange with Bluetooth. The bits are cleared to release it.

## One-time memory

1536 bytes in three banks of 512. A byte is read as a word: `0x24800 + 4 * n`, `0x25000 + 4 * n`, `0x25800 + 4 * n`. For reading, `0xabc` bit 1 switches the supply on (the second bank has none, the third has bit 11), and `0xac0`
bit 0 says when it is there. **Writing** needs `0xabc` bit 0 and `0x24000` bit 0 and cannot be undone; nothing here does it. The ROM copies everything to RAM when it starts (`0x4045d0`; pointer at `0x404584`, 0: no copy) and has
a function to read (offset, buffer, length; 0 = good) in its table: `[[0x404580] + 12]`.

What the closed "otp" program (25 KB, most of it templates of board data) does with it:

- **It writes the one-time memory, too.** With bit 0 of byte `0x1fa4` of the board data it burns the bytes `0x1fa5`, `0x1fa6` into the places 3 and 5 if both are empty, with bit 1 the bytes `0x1fa7`-`0x1fa9` into 12, 45, 46 if 45 and 46 are.
  The board file of the SM-T585 has both bits set, and its chip holds just these values.
- **Crystal.** Two capacitors, a signed byte each. Three generations of places: byte 10 and 9, if 10 is not 0 and byte 1 has bit 2; else 9 for both, if it is not 0 and byte 1 has bit 3; else 5 and 3, if one is not 0. The first goes to byte `0x40` of the
  board data and the second to `0x41`, as `(value + 110) & 0x7f`; bit 6 of byte `0x11` is cleared.
- **Thermometer.** 13 bytes from `0x1bf`, a row of bits, lowest first: 10, 10, 9, 9 bits: `x0`-`x3`, 8 bits `e`, 9 bits `f`, 9 bits `g`; from bit 64 on another `x0`-`x3`. All 0 in the first three bytes: nothing measured; the second set counts if
  one of its first three bytes is not 0. If `x0 != x1` and `x2 != x3`:
  gain `= ((x0 - x1) << 17) / ((x2 - x3) * 700)`, offset `= ((x2 - x3) * ((x1 - 500) * 1024 + 0x57544) / ((x0 - x1) << 10) - x3) / 2`, all with signs and rounded towards 0. 16 bits of gain and 8 of offset go to `0x1f0c` (second set: `0x1f10`), and
  `f | g << 9 | e << 18` to `0x1f14` (`g` only with a second set). If byte `0x89` is 0 and bit 0 of byte `0x1f13` is set, `0x89` becomes `0xbd`.
- **Kind of chip**, byte `0x24` of the board data: 17 if `0x8f0 >> 18` is 14 or byte `0x15` has bit 6, else 49 if byte `0x156` has bit 0, else as it was.
- **Changes of the board data** from place `0x200` on, a packed stream relative to one of eight templates. The SM-T585 has none (all 0), so this is not described any further.
- Asked with the parameter 16, it answers with the number of the board: bytes 41 and 42, `<< 8`; 0: none.

Of the 8124 bytes of the SM-T585's board data 8 change: crystal and thermometer. A model of the above gives the same as the closed program, byte by byte.

## Mailboxes, the way to the host

Four mailboxes with a ring of descriptors in each direction. A descriptor is `{ control, buffer, next }`; control bit 31: belongs to the hardware, 30: end of the message, room in the bits 12
and up, length below. After giving back descriptors, a write to the control register of the ring makes the hardware look again.

- Control messages (WMI, set-up) come in **mailbox 0, data frames in mailbox 1**. Everything to the host goes through mailbox 0.
- **A descriptor must not lie across a multiple of 4 KB.** It has 12 bytes; if one does, the mailbox stops there for good, and it depends on the size of some other variable whether that happens. Align them to 16.
- The host pads to blocks of 256 bytes.
- **A credit is a buffer.** The host writes as many messages as it has credits, several in one go. If there are fewer buffers, messages vanish. The driver sometimes says
  `tx overflow interrupt error`, often nothing.
- **Never give the host more than 20 credits of 1792 bytes at once.** It puts up to 32 messages into one transfer. A transfer has to end at the end of the mailbox's address range, so the driver begins that much before the end. Mailbox 1 has
  36 KB, 32 messages are 56 KB: it begins in the range of mailbox 0, and all these frames arrive there. (This is a fault of Linux's `ath10k_htc_send_bundle_skbs()`, seen in 7.3.)
- **Better: change mailboxes.** The driver sets bit 0 of `hi_acs_flags` (`0x4008c0`). If the firmware sets bit 16 before it starts, frames come through mailbox 0, which has 56 KB, exactly the 32 messages, and commands through
  mailbox 1. The messages that connect the services stay in mailbox 0. With 32 credits instead of 20: 89 instead of 85 Mbit/s. A credit is only a promise of a buffer: with 60 of them, more than two transfers' worth, the host never waits for new ones (36 KB of messages at once are the limit for mailbox 1, not for mailbox 0).

### Receiving at full speed

What limits TCP to the tablet at 97 Mbit/s, while the closed firmware reaches 104 to 112? Measured with counters in the firmware (`-DEXPERIMENT`, `mbox_share`), 27 December 2026:

- 550 transfers/s with 14.5 messages each; 82 % of them are full (16). The host reads during 91 % of the time: **the bus is the limit**, not the radio and not the processor of the chip. (Copying a frame into the message took 39.5 us byte by byte, a third of the processor's time, and 12.7 us with whole words: worth having, but it changed the speed by 2 % only.)
- With UDP alone the host takes 10,100 messages/s, with TCP 8,300: the difference is its own acknowledgements, which go over the same bus.
- The phone sees one acknowledgement for 6.2 packets, with the closed firmware for 8.6, and the tablet has 4,650 interrupts/s instead of 3,350.

Tried without success: collecting messages for longer (14 and 16 instead of 12), acknowledgements for longer (4 ms instead of 2), a short message in front that claims the length of the longest one, so that data can follow it in the same bundle, and a second bundle that waits behind the first (95 to 98 Mbit/s, as before). What the closed firmware probably does in addition: it announces the next bundle in the trailer of the one before (records 2 and 3, "lookahead"), so that the driver takes several in one go and Linux joins more packets before it answers. That needs room for three bundles, 86 KB, which we do not have.

What does help a little (28 December): **two packets in one message.** A message has whole blocks of 256 bytes, so a packet of 1500 bytes with its headers (8 HTC, 76 HTT, 26 of 802.11, 8 LLC) takes 1792 on the bus; two of them, packed as an
A-MSDU, take 3328, and mac80211 takes that apart on its own. The host then reads 71.7 instead of 76.1 ms for each megabyte. How it has to look, found out the hard way:

- Nothing is copied: the message consists of two descriptors, only the second with the bit "end" (30). Each has to begin at a whole word; the first two bytes of the second packet therefore go behind the first one.
- The bit for A-MSDU is in the QoS field (0x80). Linux only accepts one if it was encrypted, so the message needs the packet number (flag bit 12 in the first word of the description, then 48 bits), of the later packet.
- mac80211 sorts by sequence numbers and would wait for that of the second packet. Frames with the policy "no acknowledgement" (QoS field, 0x20) pass it unsorted. So the firmware sorts out itself whether something is missing: as long as nothing is,
  packets go directly. At the first gap it hands over a block ack request with the number that is missing, which moves the window of mac80211 there, and from then on every frame goes the normal way until the gap is closed.
- Only as a station: as an access point nobody has tried it.
- Messages longer than 4096 bytes are refused by ath10k. All messages of a bundle have the length of the first one, up to 32 KB in total: at most 9 pairs.

### Bundles

For every single message the host needs an interrupt and reads some registers: 2-3 ms. So several should go together. In the header of the first message (HTC, 8 bytes) the upper half of the
second byte says how many more follow. The host takes the length of the *first* one, rounded up to 256, for all; so nothing longer may follow, and shorter ones are padded in the descriptor.
At most 16, together 32 KB. **All have to be for the same
endpoint**: the driver looks only at the first one's, and an answer to a command that comes along with data frames ends up nowhere. Our way: what comes up while the host is reading goes out together afterwards. 20 us instead of 2800 per frame.

### Credits for data frames

By default the driver wants a report for every frame, and does not count credits for frames. With bit 17 of `hi_acs_flags` (`0x4008c0`, `HI_ACS_FLAGS_SDIO_REDUCE_TX_COMPL_FW_ACK`) set
before it connects, it counts, gets credits back in bulk (HTT message `0x0f`, number in the upper 16 bits) and only wants reports for frames with bit 15 in their flags (logging in and out).

## Host protocol

WMI in the TLV variant, HTT 3. Numbers and layouts are in `wmi-tlv.h` and `htt.h` of ath10k. What a minimal firmware has to do for a connection:

| Host | Firmware |
|---|---|
| `INIT` | `READY` with the address, `SERVICE_READY` before it |
| `START_SCAN` | events: started, on another channel, finished; frames as `MGMT_RX` |
| `VDEV_CREATE`, `VDEV_START` | tune, `VDEV_START_RESP`. The channel comes with the power that is allowed there |
| `PEER_CREATE` | HTT `PEER_MAP` with a number for the station. The driver waits 3 s for it |
| HTT `TX_FRM` | send; with checksums of TCP and UDP to be completed if the flags say so |
| `VDEV_INSTALL_KEY` | `VDEV_INSTALL_KEY_COMPLETE` |
| `PEER_ASSOC`, `VDEV_UP` | - |
| `VDEV_STOP` | `VDEV_STOPPED` |

Received data goes up as HTT `RX_IND`: 802.11 frame, decrypted, without the header and check value of the encryption, behind 76 bytes of description.

**Monitor mode in the driver.** Frames that come as WMI management events are not shown to monitor interfaces, so everything has to go as HTT `RX_IND`. That needs a station the driver knows: the firmware announces two
that do not exist (`PEER_MAP`) when an interface of type monitor (4) goes up, and takes them back (`PEER_UNMAP`) before it is removed. The driver clears the bit "protected" of each frame, unless the station uses CCMP
(`SEC_IND`) and the frame has a traffic class: then it sets the bit and writes a CCMP header from the packet number in the description. So such frames are sent to it without theirs and come out as they were.

**Rates of received frames** have fields in `RX_IND` that the original leaves empty and the driver ignores: byte 11 has bit 7 "valid", bit 5 "802.11b", bits 1-4 the rate code; bytes 36-38 and 40-42 the two SIG words of HT or VHT,
byte 39 the kind (4: slow, 8: HT, 12: VHT). They are the words the hardware writes in front of a packet (`radio_start[5]` to `[7]`), only the first packet of a bundle has them.

**Sending from a monitor interface.** The driver calls such frames raw (packet type 0 in bits 5-7 of byte 1 of `TX_FRM`) and drops them itself, unless the container of the firmware announces `raw-mode` (feature 10) *and* the driver is patched, or the whole
device is in raw mode (module parameter `rawmode`), where the driver no longer lets the chip encrypt anything.

**Switching off.** The driver sends `PDEV_SUSPEND` (`0x11001`) and waits one second for HTC message 6 on endpoint 0.

## Setting up the radio

The ROM has it all: reset of the MAC (`0x9398c0`), register values for the band, tuning, calibration. What it does not say:

- **Calibration only runs from the second call on.** Tune twice after the start.
- Its calibration of the receive filter switches the antenna off and leaves it like that.
- After changing values of the gain control the baseband has to be restarted: `0x1a20c` = 0, then 1.
- `0xf0ac` and `0xf148` have to be set before anything is heard, see [Bluetooth](#sharing-with-bluetooth).
- **`0x19e20` = `0x0a6bbbce` on 2.4 GHz** (in ath9k `AR_PHY_CCA_CTRL_0`). The ROM's tables leave `0x0a6803ce` there, and with that the beacons of our access point are 9 dB weaker: 1 to 3 Mbit/s instead of 60 in a bad hour. It is in
  no table, the closed firmware sets it while it runs. `0x19e6c` = 4 (instead of `0x24`) goes with it, about 1 dB or nothing.

**The register tables.** The ROM's tables are for an earlier revision of the chip. It loads them through a list of 50 places at `0x413640`, each two words: rows << 16 | kind << 8 | 1, address. The closed firmware puts newer ones there. A row is a
register followed by: kind 0 one value; kind 2 the values for 2.4 and 5 GHz; kind 1 those for 2.4 GHz 20 and 40 MHz, 5 GHz 20, 40 and 80 MHz.

| Place | |
|---|---|
| 1, 3 | MAC (3: by band) |
| 2, 4, 14 | baseband (4: by band, 14: by width) |
| 5 | analogue part, only if `0x6014` is not `0xcc008711` yet |
| 6, 7, 10 | gain of the receiver: a table at `0x1a000`, a second one at `0x1b000`, limits. Two versions, chosen by the board data, **not** by the band: bits 0-2 of byte `0xe7` (5 GHz) or `0x167` (2.4 GHz). Place 7 is not in the closed firmware's list, only in the one it works with |
| 8, 9, 11 | gain of the transmitter (9: written through `0x1a7f0` address, `0x1a7f4` data). Two versions, bits 4-6 of the same bytes |
| 17-20 | filters, through `0x19894`/`0x19898`; 17 and 19 or 18 and 20, depending on bit 10 of `0x1a208` |
| 21, 23, 49 | more filters, transmitter, supply |

Then on 5 GHz ten analogue registers get values for each 50 MHz from 4800 MHz on (ROM: `0x9575d0`), and what follows in the ROM builds on all this. So the tables have to be loaded at that point: our function `tables_load()` is called through the
pointer at `0x4131b0`. Written later, they destroy the settings for 5 GHz. `scripts/tables.py` finds the newer tables in the closed firmware. With the ROM's old ones 13 % of the packets get lost on 2.4 GHz.

**Two gain tables for the receiver.** `0x1a340` bit 29 decides which bit of the limits (`0x19e44`) says which one counts: 1: bit 24, 0: bit 25; then 0: `0x1a000`, 1: `0x1b000`. On 2.4 GHz `0x1a340` has to be `0x20000000`,
which means the second one; the ROM leaves `0xa0000000`, and with bit 31 the channel is busy 70 % of the time. On 5 GHz it is 0. Without the second table the receiver is deaf with the newer limits.

**The offset of the receiver** (`fw/offset.c`). Amplifiers and mixers add a constant voltage, more at high gain and different on each channel. To the unit that looks for frames that is a very regular signal: without a correction it finds 30000
"frames" per second on 5180 to 5320 MHz and from 5700 on, and the channel is busy two thirds of the time. Two converters (I and Q, 0-255, 128 is about nothing) add a voltage of their own, taken from tables behind `0x1a7f0` (address)
and `0x1a7f4` (data), upper half for a second antenna:

| Address | |
|---|---|
| `0x300`, 32 values | by first amplifier (8 steps on 2.4 GHz, 7 on 5) * 4 + mixer (4) |
| `0x380`, 16 | what is added, signed: second amplifier (4) * 4 + third (4) |
| `0x3c0`, 4 | the closed firmware has values here from a measurement with `0x19e6c` = `0x21`; it works without |

- The hardware measures on its own with bit 11 of `0x1a2c4` set when a calibration starts (bit 0), as many values as the lowest bits of `0x19e6c` say, into `0x19fa0`...: I, Q, I, Q, 8 bits each. With 7 of them and the amplifier of the antenna
  off the later stages can be calculated: with `s` = value, `a = 0.289 (s6 - s3)`, `a + b = 0.354 (s5 - s3)`, `a + b + c = 2.755 (s4 - s3)`; the base is `s0 - a - b - c`, and what is added at second stage `i`, third stage `j` is
  `D[i] (c + b E[j])` with D = 1.36, 1.22, 1.10, 1 and E = 3.82, 1.97, 1.
- A meter shows the voltage: `0x6380` = `0xc12200` starts it, bit 13 is gone when it is ready (some 20 us), I in `0x63d0`, Q in `0x63d4`, signed. `0x63cc` sets the converters by hand, I | Q << 8, if the lowest two bits of `0x63c4` are 0.
- The first stages depend on the channel: with the highest gain find the value where the meter shows 0. The difference to `s0` gets less with the gain. First amplifier, 2.4 GHz: 0.0025 0.0056 0.0154 0.023 0.048 0.095 0.184 1;
  5 GHz: 0.0115 0.024 0.049 0.106 0.204 0.32 1. Mixer: 0.295 0.414 0.633 1 and 0.303 0.426 0.645 1.
- Setting the gain by hand: 2.4 GHz `0x6000` bits 20-22 and 18-19, 5 GHz `0x6200` bits 6-8 and 4-5; then `0x6164` bits 10-11, `0x615c` bits 26-27. The whole thing takes 0.6 ms for a channel.

**The noise** measured afterwards (`0x19e1c` bits 20-28, signed dBm) is then the same as with the closed firmware on every 5 GHz channel, within 1 dB.

**The synthesizer.** `0x61a4`: bits 2-9 whole part, 10-31 fraction, bit 0 there is one, bit 1 hold while writing. Frequency = (whole + fraction / 2^22) * crystal * 3 * (d + 1) / 20, on 2.4 GHz / 40, crystal in units of 100 kHz (480). d is in `0x61bc`: bits
28-30 for 2.4 GHz, 25-27 up to 5300 MHz, 22-24 above. That gives 72 MHz a step on 2.4 GHz and 144 on 5 GHz. `0x6194` bits 2-3: range, with limits at 5050, 5300 and 5700 MHz. **The ROM's function (`0x940980`) calculates with 4 instead of 3 on
5 GHz and tunes to 4170 MHz instead of 5560**: replace it through the pointers at `0x413860` and `0x413864`.

The control register of the calibrations is `0x1a2c4`, in ath9k `AR_PHY_AGC_CONTROL`: bit 0 gain, 1 noise floor, 11 offset, 15 `ENABLE_NF`, 16 filter, 17 `NO_UPDATE_NF`, 19 carrier leak, 20
peak detector.

## Receiving

Rings of pointers to buffers. The hardware writes a description into the buffer, whose parts can be placed anywhere: attention, frame start, packet start, end, radio start, radio end, a
copy of the header, the frame. Their bits are the ones of `rx_desc.h` in ath10k.

- `0x10200`: rings, `0x102e0 + 4n`: how far we are, `0x102c0 + 4n`: on. `0x17024 + 4n`: which frames go to which ring.
- **A frame that does not fit goes on in the next buffer**, which then holds only its bytes from the very beginning, no description. The lowest byte of the second word (`rx_frag_info`) says how many more there are. Nearly always these are
  damaged frames with a wrong length: some per 100,000. Who does not skip the rest reads payload as a description, and bit 31 is often set in it.
- Attention bit 30: wrong checksum, bit 31: complete. The length includes the 4 bytes of the checksum.
- `radio_start[4] & 0xff`: signal over noise in dB. `radio_end[16]`: time in microseconds. `radio_end[18] >> 8 & 0xff`: error of the baseband, numbers as in ath9k (`0x11` OFDM timing, `0x19`
  CCK timing); these only come with bit 8 of the filter `0x1803c`.
- Control frames (acknowledgements) are only in the copy of the header.
- 32 buffers are enough for 40 Mbit/s, 16 are not even for a tenth of that when the processor has to decrypt.

## The channel is busy

This cost most of the time, and was the difference between "connects sometimes" and "works".

**Signal strength is counted from the noise floor** (low byte of the fifth word in front of a frame, dB). Loading another floor moves it by as much; the original has -109 dBm on 5 GHz and -110 on 2.4. The host takes the
result as dB over -95 dBm. Without a loaded floor, as while searching, where it takes too long, it is the same as with the original's on 2.4 GHz and 6 dB more on 5 GHz. Of a frame with 40 or 80 MHz it counts only 20: 3 or 6 dB are
missing. Only the first frame of a bundle has a valid one.

**A noise floor has to be loaded into the baseband.** "Busy" is measured against it. Without one the signal (`0x1806c` bit 11: clear) flickers, 20,000 to 40,000 changes per second. Then

- it says "free" in the middle of other people's frames, and we talk into them,
- in silence it says "busy" now and then, and the 40 us of silence before sending never come together: we waited for up to 90 ms.

Next to a busy access point 34 to 97 % of the packets got lost like that; with a noise floor none of 300. How to load one (`ath9k_hw_loadnf`): value in half dBm into the lowest 9 bits of
`0x19e1c`; clear bits 15 and 17 of `0x1a2c4`; set bit 1, which clears itself. **Only while the receiver is running**, otherwise nothing happens. Whether it worked is visible in bits 20-28 of
`0x19e1c`, which then show it in dBm. With our gain -104 dBm is right: from -108 on everything counts as busy, at -96 weak stations get lost.

**Thresholds.** The receiver starts on anything that looks like the beginning of a frame, and is deaf until it notices. After each of these the MAC waits for `EIFS`, 362 us, while others
wait for 30 to 100. So with much interference we never get a turn. `0x19810` bits 1-7 (power of the cyclic prefix) and `0x19e10` bits 12-17 (first step of the signal) decide how picky it
is. The hardware counts the errors: `0x1812c` those chosen in `0x18130`, `0x18134` those in `0x18138` (bit = number of the error). `radio_adapt()` follows them ten times per second.

| `0x19810` | `0x19e10` | false starts per second | beacons of 9.8 |
|---|---|---|---|
| 4 (ROM) | 4 (ROM) | 2552 | 9.8 |
| 4 | 12 (original firmware) | 918 | 9.8 |
| 20 | 8 | 256 | 9.8 |

## Sending

A queue gets the address of a descriptor of 64 words (`struct tx` in `fw/transmit.h`):

| Word | Meaning |
|---|---|
| 0 | list of parts, one for each frame: `{ address of a piece, next part, kind << 16 \| length, number, next part again }`. A piece is `{ address of the bytes, length, next, 0 }`. Kind: `0x0c03` as it is, `0x0413` a frame that the hardware completes, see [encryption](#encryption), `0x041f` the same with TCP (probably: calculates the checksum) |
| 1 | key record, first word kind << 16: 7 open, 6 CCMP. **Without a record the queue stands still** |
| 2 | widest channel << 16 (0-2: 20, 40, 80 MHz) \| queue << 12 \| sequence number of the first frame |
| 3, 4 | which frames are in it: bit n = first number + n |
| 5, 6 | packet number of the first frame for the encryption, 48 bits |
| 9, 10 | the same as 3 and 4 |
| 13 | power in half dB << 26 \| 1 << 19 encrypted \| 1 << 16 nobody answers \| 1 << 15 bundle \| 1 << 5 an answer is expected |
| 14 | frame control << 16 \| `0x8000`. **For encrypted frames the hardware takes the flags from here, not from the frame**: direction, again, asleep (`0x10`) and more to come (`0x20`) |
| 15, 16 | traffic class << 16, or `0xffff0000`: none; `0xffffffff` |
| 18, 19 | `0x10000000`; 19 is `0x13000000` for HT bundles, `0x03000000` for VHT ones |
| 20 | attempts: first series << 16, second << 20; channel widths of the first << 24, of the second << 28 (bits: 20, 40, 80, 160 MHz) |
| 21-24 | first series, 20 MHz: half dB << 20 \| 1 << 16 (antenna) \| microseconds; rate << 24 (VHT: \| bytes of padding); symbols << 20 \| bytes with checksum; frames << 16 \| 1 if OFDM. First word: bit 31 one symbol more, bit 30 LDPC, bit 28 short guard interval; the lower half of the last one is the smallest distance of two frames in units of 4 bytes |
| 25-36 | first series, 40, 80, 160 MHz. **The hardware takes the widest one for which the channel is free at that moment.** Narrow takes longer, so that entry may hold fewer frames |
| 37-52 | second series, the same |
| 53 | **address for the report**; 0 ends in a bus error |
| 54, 55 | `0x80000000`, 8 |

Rates: `0x43` 1, `0x42` 2, `0x41` 5.5, `0x40` 11 Mbit/s; OFDM `3` 6, `7` 9, `2` 12, `6` 18, `1` 24, `5` 36, `0` 48, `4` 54; `0x80 | MCS` HT; `0xc0 | (streams - 1) << 4 | MCS` VHT.

**Times, lengths and symbols have to be exact, or a VHT packet ends after 1 to 2 us with `0x200` in the last word of the report, or is on the air and nobody understands it** (`fw/transmit.c`: `airtime()`,
`one_more()`, `go()`; checked against 79 packets of the original in `test/airtime.c`):

- HT 36 us + 4 us per symbol, VHT 40 + 4. With the short guard interval 3.6 us per symbol, the sum rounded up.
- Bit 30 of the first word: **LDPC**, the better error correction. Only for those who can receive it (the driver says so: flag `0x10000` of `PEER_ASSOC`). Symbols = (16 + 8 * bytes) / bits per symbol, rounded up; without LDPC 22
  instead of 16.
- LDPC sometimes needs **one symbol more** (IEEE 802.11, 19.3.11.7.5). With HT the hardware sees to that itself. With VHT bit 31 of the first word has to be set and the time is 4 us longer; the number of symbols in the third
  word stays.
- `bytes` of a bundle: each frame with 4 bytes in front, header and check value of the encryption and checksum, rounded up to a multiple of 4, **but not the last one**.
- A frame may begin every 8 us. The hardware fills short ones up with empty words, but **they count**: each frame but the last takes at least 4 * distance + 4 bytes. That differs for each rate and width.
- VHT fills up the last symbol. The lower half of the second word has the number of bytes for that: `(symbols * bits - 16) / 8 - bytes`, rounded down; without LDPC 22 instead of 16.

Smallest distance of two frames: `bits * 2 * 27 / 800`. The original keeps an entry below about 3900 us. Bits per symbol, one stream, MCS 0-9:

| MHz | |
|---|---|
| 20 | 26 52 78 104 156 208 234 260 312 - |
| 40 | 54 108 162 216 324 432 486 540 648 720 |
| 80 | 117 234 351 468 702 936 1053 1170 1404 1560 |

The original puts two packets into one frame on 5 GHz (A-MSDU, kind `0x041d` with 3088 bytes); single ones have kind `0x041e` there and `0x041f` on 2.4 GHz.

The report has 32 words: 0-7 time of each attempt (23 bits, microseconds, start of the frame); **16 bit 31: everything arrived**, bits 0-11 the number that the answer begins with, 17 and 18: a bit for
each frame from there on; 21: there was an answer to an attempt with 20 MHz (`1`), 40 MHz (`0x10`), probably 80 MHz (`0x100`); 27: bit 31 finished, bits 24-27 number of attempts.

Queue registers, `q` = 0-9: `0x10800 + 4q` start, `0x10840` busy, `0x10880` stop (has to be written back to 0), `0x109c0 + 4q` = `0xa00`, `0x11000 + 4q` = `1 << q`, `0x11040 + 4q` =
slots before sending << 20 | largest random number << 10 | smallest, `0x11080 + 4q` = `0x8200a`, `0x11100 + 4q` = `0x01001002`.

**Bit 12 of the last one makes the random pause grow after a failure.** Without it all eight attempts are over in 2 ms, and whatever disturbed the first disturbs them all: one frame in nine
was lost, now one in a thousand.

Slow is not safe: with interference that we do not hear, 6 Mbit/s loses more than 24, because the frame is longer on the air. So the rate is chosen by what was acknowledged, not by falling
back to slower ones.

### Traffic classes (WMM)

Every frame of a station with 802.11e has a class (TID 0-15) in its QoS field, and four groups of them wait differently long before sending: background (1, 2), best effort (0, 3), video (4, 5), voice (6, 7).

- The driver names the class of each frame: bits 6-10 of the flags in the HTT description (word `m[1]`), 16 and above: none.
- Command `0x500d`: the network, then four times 8 words in the order best effort, background, video, voice: (header), smallest random number, largest, slots before sending, longest time on the air in units of 32 us (0: one packet),
  two flags (admission control, no acknowledgement). A client gets these numbers from the access point, a hotspot from hostapd. They go into `0x11040 + 4q`, see above.
- **Each class has its own sequence numbers and its own agreement about bundles.** Within a bundle all frames are of one class, and the class is also in the first block and the additional data of CCMP: with the wrong one the
  receiver throws the frame away as a forgery.

The original uses one hardware queue for each group. `fw/station.c` uses a single one and decides itself what comes next: voice first, background last, but after 8 times in a row the other way round, so that nobody starves.
A frame that is in the hardware is never overtaken, which costs at most the time of one bundle, some 4 ms.

## Encryption

The hardware does CCMP in both directions, at any speed. In software it takes this processor 1.2 ms per frame of 1500 bytes.

The **key record** has 14 words and lies anywhere in memory: `{ 6 << 16, receiver (6 bytes), sender (6 bytes), key (16 bytes), 0... }`, everything in the order of the bytes on the air.

**Sending.** The frame in memory has a header of 24 bytes, no field for the traffic class, no room for anything. Its "protected" bit has to be set already, or the other side cannot decrypt it.
The hardware inserts the traffic class (2 bytes), the CCMP header (8) and appends the check value (8). The length in the list of parts counts all that, but not the checksum.

**Management frames** (802.11w, PMF; needed for WPA3): bits 8-15 of `0x18344` are the first byte of the nonce for them (`MGMT_QOS` in ath9k). The standard wants `0x10`, after a reset it is `0x0f`: the hardware then finds the key, decrypts with the
wrong nonce and calls every one of them forged. When sending, the driver leaves room for header and check value, and the firmware encrypts with its own packet number, also its requests for bundles.

**Receiving.** The hardware finds the key in a table, `0x1867c` its address, `0x18680` places (128), `0x18684` how many to look at (16), `0x18688` = `0x600000`. An entry is `{ first 4 bytes of the sender,
last 2 bytes | key number << 16 | group << 18 | 1 << 31, address of the key record }`. Its place, or one of the next 16 behind it:

    v = last 2 bytes << 9 | key number << 5 | group << 4
    v = (v & 0xffff) + (v >> 16)
    place = (v ^ v >> 8) & 127

With each frame it says what it did: the first word of the frame start has the kind of encryption (bits 28-31) and the place in the table (0-10), the attention bits 3 and 4 mean that it found no key, 29
that the check value was wrong. Headers and check value are still in the frame. Before trusting it, compare the place with the key that you expect.

After a change of the key there are still frames in the ring that were decrypted with the old one: with their high packet numbers they would lock out all new ones. Throw them away.

## Bundles (802.11n)

**Receiving** works by itself: the hardware splits them and answers for all. Only the first frame says something about rate and strength (attention bit 0). What was sent again comes later, so the check of the packet
numbers has to wait until the frames are sorted. The driver lets Linux do both if the firmware sends HTT `SEC_IND` (`0x0b`, kind 6 | `0x80`) after installing the key, and gives traffic class and packet number with
each `RX_IND`. Linux also answers when the access point wants to begin with bundles.

**Sending** is the business of the firmware: ask (`ADDBA`), wait for the answer, then send up to 64 numbers from the oldest one that is missing. In a bundle each frame has 4 bytes in front of it and is filled up to a multiple of 4,
except for the last. The hardware does that; for the length in the descriptor you have to calculate it. All frames have consecutive packet numbers in the way of their sequence numbers, so a frame keeps its own when it is sent
again. The original sends 20 frames in 3.5 ms.
So packet number and sequence number have to go together **for each traffic class**. We first counted packet numbers for all classes together: a frame of another class in between moved them apart, and when a frame of a bundle was repeated, the access point got the next ones with lower packet numbers than that one, took them for a replay and threw them away. TCP fell from 95 to 60-70 Mbit/s as soon as something was sent with another priority. Now each class takes blocks of 4096 packet numbers, one for each turn of the sequence number, and a bundle ends where a block ends.

**A frame that is given up** leaves a gap, and the other side keeps everything behind it for a while in case it still comes (a router here: 0.3 s). A block acknowledgement request (control frame `0x84`) with the oldest number that
is still to come ends that. Before that a frame is tried 20 times, from the third time on more and more slowly.

**Sending with 40 MHz** works on 5 GHz: 150 Mbit/s on the air, 97 % arrive. On 2.4 GHz only 7 % did, and the original does not do it there either.

**40 MHz**: mode 7 and the middle of both channels for the ROM's function. It is not optional: if the driver has said that it can do it, the access point uses it, and with a receiver of 20 MHz these frames do not even show up as errors.

## Transmit power

- The descriptor wants half dB (dBm with this board). The ROM works out a table per rate from the board data at `0x40a310`: 16 bits each: 4 rates 11b, 8 OFDM; HT with
  20 MHz, 8 with one stream and 8 with two, the same for 40 MHz; VHT with 20 MHz, 10 and 10, the same for 40 and for 80 MHz.
- Its function for everything (`0x94cc24`) crashes, because it reads a 16 bit value at an odd address. The parts it calls work: see `power()` in `fw/radio.c`.
- The closed loop needs the temperature every two seconds.
- Limits: what the board can do (19 dBm at 1 Mbit/s, 18 at 6, 16 at MCS7 here), and what the host allows for the channel. **Without a limit from the host this firmware sends nothing.**
- `0x180e8`: power of the acknowledgements that the hardware sends itself.

**The output stage for 5 GHz distorts at less power than the board data allow, and how much less depends on the channel.** The finer the steps of a rate, the sooner that matters, and it is a cliff: 2 dB lie between "all arrive" and "none".
Tablet to a router some metres away, share of the frames that arrive, 28 December 2026:

| channel 36, 20 MHz | 5 dBm | 7 | 9 | 10 | 11 | 12 | 13 (board data) |
|---|---|---|---|---|---|---|---|
| MCS4 | 95 | 95 | 97 | 96 | 97 | 93 | 93 |
| MCS5 | 96 | 97 | 94 | 96 | 94 | 84 | **48** |
| MCS6 | 94 | 99 | 95 | 96 | 83 | 19 | **2** |
| MCS7 | 96 | 95 | 90 | 86 | 33 | 0 | **0** |
| MCS8 | 85 | 32 | 0 | 0 | 0 | 0 | **0** |

With 40 and 80 MHz the cliffs are at the same power, within 1 dB. On channel 100 there is none up to 12 dBm; there MCS7 needs it all: 18 % arrive with 9 dBm, 76 % with 12. On 2.4 GHz none up to 16 dBm. The closed firmware sends with the
powers of the board data, as we did (its descriptors for MCS4: 13, 12 and 11 dBm with 20, 40 and 80 MHz).

No register that differs between the two firmwares moves the cliff. So the power is learned like the rate (`learn_with()` in `fw/station.c`): for each modulation from MCS5 on, what arrives with 0, 2, 4, 6 and 8 dB less. With 20 MHz on channel 36
46 instead of 33 Mbit/s with TCP (there still with fixed limits), and on channel 100 with 5 dB more than allowed by the board data, to get above the cliff there too, 45 instead of 30; without that no difference.

## Addresses and filters

- `0x18000`, `0x18004` (lower half): our address. `0x18008`, `0x1800c`: address of the access point, and our number in its network << 16.
- `0x180e0`, `0x180e4`: which bits of the address count. After a reset 0: then **the hardware acknowledges frames for anybody**. Has to be all ones before the receiver is switched on.
- `0x1803c`: filter, the bits of ath9k's `AR_RX_FILTER`.
- Monitor mode: filter `0x189cbf` (bit 5: whoever it is for). The mask of our address stays all ones, so nothing is acknowledged that is not for us. Control frames are only in the part of the
  buffer for the header, with their length in the usual place.
- `0x18084`: for how long others have reserved the channel (NAV).

## While the host sleeps

`fw/wake.c`. Linux calls it WoWLAN, here with the trigger "any": the connection stays while the tablet sleeps.

**What the host says**, in this order: which events may wake it (`0x13003`: vdev, on, bits), a pattern of bytes (`0x13001`; always its own address, so: frames only for it), how often a router advertisement may do so (`0x13001` with kind 6, seconds at the end), every how
many beacons to listen (`0x5008`, parameter 4), the keys of the login (`0x19001`, see below), its addresses (`0x17001`: two of IPv6, two of IPv4, more of IPv6), and at last `0x13004`: "I sleep now". The answer is the HTC message 6. *After it nothing may be sent*, so it has to
wait until the host has fetched everything, also the credit for this last command: without it the host could never send the next one.

**To wake it**, pin 10 goes down and up every millisecond until something comes from the host; that is `0x13005`, answered with the event `0x13001` (vdev, flag, reason, length). Then the frame that was the reason may follow. The numbers of events and reasons are in ath10k's `wmi.h`.
From the ping of another computer to the first answer it takes 250 to 330 ms (closed firmware: 330 to 340), most of it is Linux waking up.

| comes | what happens |
|---|---|
| ARP or IPv6 neighbour discovery for one of its addresses | answered by the firmware |
| group key handshake | answered by the firmware (`fw/rekey.c`), the new key goes into the hardware. The host gets the replay counter when it asks (`0x19001` with bit 26, event `0x19001`) |
| a frame only for it | wakes it |
| end of the connection, change of the channel, no beacons for 6 s | wakes it |
| router advertisement | wakes it, at most once a minute |
| anything else for everybody | thrown away |

The group key handshake: message 1 is checked with the KCK (HMAC-SHA1 or AES-CMAC, by the version in the message), the new key is unwrapped with the KEK (RFC 3394). Message 2 has the same replay counter, no data and a check value of its own. If there is also a key for management
frames (802.11w), Linux has to know it, and it is woken. The kernel's driver says that the closed firmware cannot do version 0, which WPA3 uses. Ours can, but we have no WPA3 network to try it.

**Being on another channel for a while** (Wi-Fi Direct listens like that, and agrees with others): for the driver it is a search of one channel with flag 1 (only listen) and without flag `0x20`. In the TLV protocol that flag means
"no requests of others", the driver turns it round; all ordinary searches have it. Then requests to search (`0x40`) and all management frames for the own address go up. The filter needs more than bit 7 to let the requests through
(`0x189cbf` works). Frames the host wants to send for this interface go out at once on this channel, with 6 Mbit/s, and it waits for the report of each.

**Direct links (TDLS)**: service 36. Linux and wpa_supplicant do all the talking; the firmware only gets one more station in the same network, with a key of its own. The driver sends packets for it in Ethernet's format (kind 2 in the
description: addresses, type, data), and the firmware makes a frame of them: neither to nor from an access point, third address: the network. While there is such a partner the radio stays on, because it does not know when we sleep.
Event `0x20001` with structure 202 (address, 1, 0, interface) tells the driver that it does not answer any more. The two commands `0x20001` and `0x20002` can be ignored.

**Searching by itself** (`fw/seek.c`; service bit 17, Android: PNO). With the screen off and no network the host gives a list of names that it knows (`0x18001`: flags 2 = begin, 1 = end; how often: a short period for the first rounds, then a long one; per name whether it hides, and the least strength).
We search on these channels again and again. The host only gets the beacons and answers of those that it knows, then the event `0x18001`. If it sleeps it is woken, reason 0. Without any network the radio sleeps between two searches, 99.9 % of the time.

## Being an access point

`fw/ap.c` and the parts for stations in `fw/station.c`. Tried with a phone as client, WPA2, 2.4 and 5 GHz.

**Two clocks.** `0x1054` (64 bits with `0x1058`) is the one that ath9k knows; as a client it takes over the time in the beacons of the access point. `0x10d4` (with `0x10d8`) goes on by itself. Our own beacons use the second one, so the tablet can be connected
to a network and be an access point on the same channel (a repeater). What the hardware puts into our beacons and answers is also this clock.

**Timers for beacons**, in microseconds:

| | next | period | switched on by | clock |
|---|---|---|---|---|
| time of the beacon (TBTT), first clock | `0x1064` | `0x1084` | `0x10bc` bit 0 | `0x1054` |
| time of the beacon, second clock | `0x10dc` | `0x10fc` | `0x1134` bit 0 | `0x10d4` |
| the beacon queue may start: 512 us before | `0x1068` | `0x1088` | `0x10bc` bit 1 | second if `0x1150` bit 1, otherwise first |
| the processor should prepare one: 5120 us before | `0x106c` | `0x108c` | `0x10bc` bit 2 | second if `0x1150` bit 2, otherwise first |

`0x64000` belongs to `0x10bc`. They go on by themselves by their period. `0x18120` bit 3 lets the hardware put the time into frames.

**The time of the beacon must be on**, for the clock in use. Nothing is sent that would not be over before the next beacon. With the other two on and this one off, the time of the next beacon stays in the past, and *no queue sends anything any more*, without an
error: `0x10840` shows them busy for ever.

**The beacon queue** is number 9: mode `0x109e4` = `0x18a2` (bit 1: opens with the second timer, bit 7: beacons; the rest as in ath9k's `AR_Q_MISC`), `0x11064` = `0x100000` (no random pause), `0x11124` = `0x03250000`. `0x11100 + 4q` is
`AR_D_MISC` of ath9k: bit 16 beacons, 17-18 holds back the other queues, 21 no pause afterwards. The descriptor is like that of any other frame with the bits `0xc10060` in word 13 and `0x00808000` in word 14. The closed firmware uses queue 8 for the
frames for everybody after it; ours sends them with the ordinary queue as soon as the beacon is out.

**Bits of word 13** below the transmit power: 16 nobody acknowledges, 24 the time goes into the frame (answers to searches, together with bit 6), 22-23 beacons. Data for everybody has `0x10060`.

**Asking for bundles.** A client may leave the request (ADDBA) unanswered, for example because it sleeps. Ask again every 2 s: a firmware that gives up after three times sends every frame alone until the next connection, 12 instead of 95 Mbit/s.

**Data for everybody must have a rate that the beacon calls basic**, otherwise clients may ignore it. The driver says which (`VDEV_SET_PARAM` `0x15` management, `0x1f` everybody, `0x20` groups), with the same numbers as in the descriptor.

**The filter** `0x1803c` is `0x184297`: also requests of those who search, and PS-Poll. `0x18004` bit 16: we are the access point, do not take over the time of others. With several interfaces `0x180e0` / `0x180e4` has the bits of the address that count.

**Commands of the host**: service bit 0 (`BEACON_OFFLOAD`) says that the firmware sends the beacons. Then come `0x7003` (vdev, place of the TIM element, length; the frame) and `0x7007` (answer to searches), and the vdev has type 1. The TIM element is ours:
number of beacons until the next DTIM, period, bit 0 of the third byte if something for everybody follows, then a bit for each client that sleeps and has frames waiting. Keys for everybody are installed for our own address.
Event `0x6001` tells the host that a client does not answer any more.

**Clients that sleep** say so with a bit in each frame. What is for them is copied to a store of its own (24 frames), so that nobody else has to wait, and leaves in front of everything else when they wake up or ask for one frame (PS-Poll). When the store is full the next ones stay in the queue: a phone that dozes during a transfer takes up to 1.2 s to come back, and throwing its frames away costs TCP far more than waiting. Nothing waits longer than 3 s then, otherwise 8 s. If any of
them sleeps, frames for everybody wait for the beacon with count 0. Phones do not wake up for each of these: a Galaxy Note 4 hears between none and half of the single broadcasts, with the closed firmware just as with ours.

**U-APSD** (IEEE 802.11, 11.2.3.5). The host names the classes with `0xe001` (`AP_PS_PEER_PARAM`: vdev, address, 0, two bits for each class: delivered, triggers; or 1 and the length of a
service period) for each client, and with parameter 4 of `STA_POWERSAVE_PARAM` for ourselves. As an access point: a frame of such a class from a sleeping client brings it what waits here, an
empty frame with the end mark closes the period. As a client: frames of these classes go out with the bit that says that we sleep, and the radio stays on until the end mark, 30 ms at
most. Linux only asks for it as a client on request; `kmod/uapsd.c` does so for tests.

| Client, all classes, access point: Intel (Linux) | Original | Ours |
|---|---|---|
| to the idle tablet, 20 pings | 20, 101 ms on average | 20, 49 to 55 ms |
| the same with a voice frame from the tablet every 0.1 s | 20, 29 ms | 20, 31 to 35 ms |

Access point, client Intel (Linux): 64 of 64 pings, 46,000 triggers in a night. Not tried: other clients, and what it saves in a real call.

**Not done**: more than 17 clients, clients that only know 802.11b.

**What Linux does not let the firmware do** (ath10k in 7.3, looked up in its source). Firmware alone cannot add these; the changed driver is the branch `ath10k-features` of [linux-exynos7870](https://github.com/ElDavoo/linux-exynos7870):

| Feature | Where it ends in the driver as it is | With the changed driver |
|---|---|---|
| hotspot on channels with radar | `radar_detect_widths` and the reports of pulses only exist with `CONFIG_ATH10K_DFS_CERTIFIED`, and not at all in the combinations of interfaces for this family (`ath10k_tlv_if_comb`) | works, module option `dfs=1`, see below. **Not certified** |
| measuring distances (RTT, 802.11mc) | needs `pmsr_capa` and `start_pmsr`, ath10k has neither | works as the asking side, see below |
| channels of 5 and 10 MHz | cfg80211 refuses them: "5/10 MHz not supported any more" | sending works, module option `chanbw=10` or `5`, see below |
| Wi-Fi Aware (NAN) in a synchronized cluster | needs an interface of the type NAN, ath10k has none (`WMI_TLV_NAN_CMDID` is only a number there) | not written. Discovery without a cluster (USD) needs no driver, see below |

**Radar.** The baseband has the detector of the AR9300 family, `ar9003_hw_set_radar_params` in ath9k, at `0x19834` and `0x19838`:

- Bit 0 of `0x19834` switches it on. The original only sets this bit and leaves the thresholds (`0x6440a500`, `0x100e1f78`). The bits `0x40002000` in the filter `0x1803c` let the pulses through.
- Each pulse comes through the ring of received frames with error 5 (`radio_end[18] >> 8`), time in `radio_end[16]`, length in `radio_end[21]` (344 bytes). The data are parts with a length (16 bits), a kind and `0xbb`: five reports of the spectrum (`0xfb`), then
  the summary (`0xf8`), two words as in `phyerr_radar_report` of ath10k.
- **The duration is in units of 0.8 us**, the driver expects microseconds. A pulse of 68 us is reported as 87.
- What is recognized as Wi-Fi is no pulse. A good source for tests: the inquiry of a Bluetooth adapter next to it (pulses of 68 us), on 2.4 GHz. In 2 s: nothing without it; 490 to 1080 pulses with the original's thresholds, 1250 to 1440 with those of ath9k, which we take.
- The host decides which series is a radar. Tested on 5500 MHz, 80 MHz wide: the hotspot starts after 60 s of listening (12 single pulses, no false alarm), and after an artificial series (1 us, every 1428 us) it was on 5180 MHz 0.4 s later. **Not tested**: a real radar.

**Changing the channel of a hotspot.** With beacons from the firmware the host waits for event `0x7004` (interface, 0) after each beacon while a change is announced (element 37 or 60). Without it the countdown never ends and the hotspot stays where it is.

**Region.** The first word of the capabilities is the region of the board data (bytes 12 and 13; `0x8000` and the number of a country, here 826). A 0 there makes the driver take the rules of the USA for good, whatever country the host is in: no channels 12 and 13.

**Channels of 10 and 5 MHz.** Bits `0x20` and `0x40` of the baseband's mode `0x1a208` (in ath9k `AR_PHY_MODE_HALF` and `_QUARTER`) divide the clock of baseband and MAC by 2 and 4: 88, 44, 22 MHz. Then `0x1801c` has to say how many cycles a microsecond has
(lowest 7 bits, minus 1: 87, 43, 21), or all clocks and timers of the chip go slow too. `0x11070` slot, `0x11030` answer, `0x110b0` after a damaged frame, `0x18014` waiting for an answer: in cycles. For Linux it is a channel of 20 MHz, all channels are narrow, also when
searching, and the power is 3 and 6 dB less. Measured with a hotspot on 5180 MHz, time on the air in 102.4 ms: 235, 486 and 972 us. A computer sees it in 3 of 3 searches with 20 MHz and in none with 10. **Not tested**: receiving, for lack of a second device that can do it.

**Wi-Fi Aware without a cluster** (unsynchronized service discovery, USD, from version 4 of the specification) is done by wpa_supplicant with public action frames while it stays on a channel (2437 MHz). All that the firmware has to do is to pass on action frames for groups
(`51:6f:9a:01:00:00`) then. Tried with wpa_supplicant 2.12 on a computer with an Intel card: it finds a service of the tablet, and data go both ways. The other way round the tablet hears and matches the computer's announcements (11 in 10 s), but Android 17's
wpa_supplicant does not report them on its control interface. The Intel card does not hear frames for groups.

**Distances.** An access point with 802.11mc measures them itself; our part is to answer each frame. The hardware sends the acknowledgement a constant time after the end of a frame, and frames without 802.11n last a multiple of 4 us. So `t4 - t1` modulo 4 us is
twice the time of flight and a constant, 334 ns with an Intel CNVi card. 40 of 40 measurements side by side on 2.4 GHz, 7 frames each: standard deviation 0.6 m. **Not tested**: larger distances, 5 GHz, other access points (the constant contains their delays).

## Sharing with Bluetooth

Bluetooth is a second, separate computer on the same chip, with its own ROM and its own line to the host. Both use one antenna, one output stage and one preamplifier. They exchange short messages through a unit
that ath9k calls MCI (`ar9003_mci.c`, addresses there + `0xd800`). The names of the messages below are those of ath9k.

**Without this conversation** Wi-Fi works, but Bluetooth suffers while the tablet sends on 2.4 GHz: 2.4 to 4.3 s to connect instead of 0.6 to 1.2, single packets up to 1.7 s late. Headphones would stutter.

- `0xf0ac` = `0x1f6d` (2.4 GHz) or `0x81d6d` (5 GHz) and `0xf148` = `0x12080003` say who shares what. Without them we are deaf.
- `0x18120` bit 20 (`BT_ANT_PREVENT_RX`): the MAC does not receive while Bluetooth has the antenna. Has to be **clear**, and setting the channel sets it again.
- `0x18170` bits 13-16: from this queue on frames count as important. 5 as in the original.
- `0xf260` = 3, `0xf264` bits, `0xf268` bits 18-22 = 1, `0xf290` = `0x2ee0`, `0xf294` = `0x13601`: as in the original, meaning not known. Only with them `0xf048` shows Bluetooth's packets.
- `0xf0c0`-`0xf0df` (how strong we may send beside Bluetooth) holds what was there after power on, also with the original.

**Saying hello**, in this order: reset (`0xff`, 16 bytes of ones), 0.75 ms, then messages of 16 bytes (`0x80`; byte 4 = 12, byte 5 = what): go on talking (3), version? (0), status? (2, byte 6 = 1); **wait until it reports**
(`0xf038` bit 0 or 8, a few ms if it slept), flags (7), then the preamplifier (`0x9c` on 2.4 GHz, `0x98` to give it away on 5 GHz) and status? once more. The preamplifier is given to us if `0xf038` bit 9 comes.

- ath9k also asks whether the other side is awake (`0xc0`) and says that we are (`0x70`). **Here Bluetooth's processor hangs after that** if it was running already. The original never sends them.
- Bluetooth can start or wake up at any time. It says so with a reset, and wants to hear the same again.
- **It asks for permission to measure its radio**: message with byte 4 = 0. The answer is byte 4 = 4, then silence until it sends byte 4 = 2, less than 1 ms to 25 ms later. Without an answer it asks every 30 ms and hangs
  after a while. The Linux driver then says `Change address command failed` and needs a restart of the device.
- Its messages come into a ring of 32 places with 16 bytes (`0xf020` address, `0xf024` length and, in the upper half, the last place written). Byte 5 = 6: something is urgent (byte 6: a connection or not, 7: number, 8: yes or no),
  up to half a second late. Byte 4 = `0xff` is text for the developers. `0x0b` and `0x18` are not known to ath9k and not understood.

**Who goes first**: `0xf0b0`-`0xf0bf` has one byte for each kind of what we send, which is compared with the priority of Bluetooth's packet. The original has 2 and 3 everywhere, so Bluetooth always wins, also with the empty packets
of an idle connection: Wi-Fi goes down from 25 to 2-4 Mbit/s as soon as one device is connected. With 4 and more Bluetooth keeps a connection, but often cannot begin one: it does that with the same low priority. So there is
no right number, and the time has to be divided. The numbers can be changed at any time; ours should not go down while a transmission of ours is waiting.

What works here (`bluetooth_divide()`): 20 ms of each 40 ms Bluetooth goes first with everything, the other 20 ms only with what is more important than `0x3b`. Nothing of this while Bluetooth is silent.

**Things that go wrong** then, each of them found by counting:

- *The rate.* Bluetooth hits some bundles, whatever their rate. Who takes that for a bad signal and goes on slower needs more time on the air for each frame, is hit more often, goes on slower... until nothing arrives. The receiver is
  fine all the time. While Bluetooth is active, bundles without any answer must not count against the rate, and bundles should be short (1.5 ms here).
- *A connection that begins.* Two devices that have found each other have 20 ms to agree. If we disturb that, ours thinks it is connected and the other one does not: it calls for 20 s, so often and so loudly that nothing else gets
  through. This happened in 5 of 26 runs. While Bluetooth searches or calls it does not announce its packets (`0xf288`, `0xf28c` count them: 0), so the first announced one is the beginning: from then on it gets 3 s for itself.
- *The transmitter hangs.* In about one of ten runs Bluetooth cuts a transmission off in such a way that no later one ever ends, and nothing is received either. After two in a row the radio is started again; that takes some
  milliseconds. ath9k also starts the chip again after what it calls a hang.

Measured on 2.4 GHz with 20 echo requests per second to a PC while the tablet sends as fast as it can:

| | Wi-Fi | Bluetooth connects in | 9 of 10 answers within | the slowest |
|---|---|---|---|---|
| Vendor's firmware (6 runs) | 2-4 Mbit/s | 0.6-1.2 s | 55-96 ms | 146 ms |
| This one without the conversation (4 runs) | 11-33 Mbit/s | 2.4-4.3 s | 200-255 ms | 1728 ms |
| This one (26 runs) | 14-24 Mbit/s | 0.45-2.2 s | 55-83 ms | 160 ms |

Not tested: sound (headphones), several devices at once.

## Traps

- After a firmware has been taken over in the middle of its work, `0x10880` still says "stop" for all queues.
- If the chip does not answer any more (`-16`), switching the SDIO host off and on brings it back (`t/powercycle.sh`). No restart of the tablet is needed.
- A computer next to the antenna is no measuring device for power: its receiver is overloaded. Acknowledgements of an access point some rooms away are.
- Measure two settings in turns of a few frames (`scripts/compare`). The air changes within seconds; one after the other shows the air, not the setting.

## Searching

- Time and load of a channel: counters with 88 MHz at `0x180f8` (all), `0x180f4` (busy), `0x180f0` (receiving), `0x180ec` (sending). The driver wants them as WMI event `0x4002` at the beginning and the end of each channel; `iw survey dump` shows them.
- A list of channels comes with command `0x3003`: MHz, flags (bit 7 only listen, 10 radar), power. Requests are only sent where neither is set.
- With a connection: an empty frame with the bit for sleeping, 3 ms for what is still on its way, then the other channel, then the same frame without the bit. 159 of 160 pings survive a search on 37 channels.

## Resting and sleeping

**Interrupts.** The ROM has the usual Xtensa dispatcher. `0x91482c` (number, handler, argument) sets a handler; if it returns 2, all bits of `0x914988` (number, bits) are taken out of `INTENABLE`, so a handler that only returns 2 is enough to
wake `waiti 0`. Numbers:

| | |
|---|---|
| 2-5 | MAC. 3: a frame has come. Which events count: `0x100a4` (0-9: a queue has sent, 10-13: a ring has a frame), pending in `0x10084`, cleared by writing 1; `0x10024` = 1 lets them through. A reset of the radio clears the mask |
| 7 | mailbox: `0x805c` which (24-27 received, 28-31 sent), `0x8058` pending |
| 8 | timers, pending in `0x844` (bit 5: the one below) |
| 26, 29 | the whole chip has woken up, wants to sleep, see below |
| 30 | watchdog |
| 31 | not the watchdog, as we thought at first: the closed firmware looks at the lowest two bits of `0x844` and goes on. Not used by ours |

**Timer** with 32768 Hz that goes on while everything else sleeps: `0x84c` time, `0x848` when, `0x850` = 4 on, `0x854` bit 0 has come (0 clears it, writing 1 makes it come now). The registers take over what is written with its slow clock: write
the time, wait for two ticks, then clear and switch it on. Otherwise it still compares with the old time and comes at once. What is written right before the radio goes to sleep gets lost.

**The radio** (MAC, baseband, analogue part): `0x941090` (3) sends it to sleep, (1) wakes it, which takes 0.12 ms. It keeps all registers, keys and rings. `0x102c` bit 2: asleep. The microsecond clock `0x1054` stands still meanwhile and is right
again afterwards. Registers of the MAC must not be touched before it is awake.

**The whole chip** sleeps, too: crystal and all clocks but the slow one are off (`fw/rest.c`). It wants to when the processor waits in `waiti`, the radio sleeps and the host allows it (the driver does so 50 ms after its last access, bit 16 of the mailbox's chip
control register). How it goes:

1. Interrupt 29: "may I?" The answer must come from its handler, and only if nothing is pending in `0x844` (bits 0-15; 20 and 25-28 are only notes; writing 0 to a bit deletes it)
2. Yes: `0x844` = 0, `0x124c` bit 3 off and 1 on, `0x8d0` = 0 ("keep awake" in the public headers of older chips, AR6003), `0xa14` bit 13
3. **The processor has to go into `waiti` again.** An interrupt ends `waiti`, this one as well. Our first two attempts failed because of that: the main loop went on after the question and woke the radio, so the chip got its yes but slept 0.7 times per second at most
4. The timer or the host wakes it. Interrupt 26: `0x8d0` = all ones, `0x103c` bits 25-27 off, `0x844` bit 13 off, `0x124c` bit 1 off and 3 on, `0x103c` bits 25-27 on, `0xa14` bit 15

What keeps it awake: an event of the MAC that nobody has fetched (`0x10024` = 0 before going to sleep), and any bit of `0x844`. The bits seem to be in the same order as in the public headers of older chips (AR6003): 5-8 timers, 11 mailbox,
13 the chip has woken up, **14 the unit shared with Bluetooth**. That one has a second register of events, `0xf26c`, and `0xf270` says which of them interrupt. If one comes that nobody clears, the chip never asks again, also not after the
driver was loaded again: Bluetooth sends one when it starts before Wi-Fi runs, so it happened after every restart of the tablet with Bluetooth on. We ask instead, with `0xf270` = 0. And three traps:

- The crystal needs some time to start again (`0x1034` bits 0-7: 194 ticks of 1/32768 s, 6 ms). The chip wakes up that much before its timer. If the timer comes sooner, the answer has to be no
- The timer can end the waiting before interrupt 26, so wait for it.
- A yes stays valid. If the processor went on instead of sleeping, take it back (`0x8d0` = all ones, `0x124c`), or the chip falls asleep at some later time when nobody expects it

**MAC and radio without power** (`fw/keep.c`). `0x90c` says what happens to them meanwhile. Bits 0, 12, 13 off and 7 on: they keep their registers. All four on, as in the closed firmware: they are switched off and lose them; baseband and keys stay. What has to be done:

1. Before the radio sleeps: reception off (`0x18048` bits 5 and 25), `0x1a354` bit 18 on, baseband off (`0x1a20c` bit 0), read the registers, `0x1a354` bit 26 on, baseband on, `0x1a354` bit 18 off. Not before the radio was set up for the first time: reading blocks then
2. In interrupt 26, between `0x844` and `0x124c`: `0x914` bits 0-2 off, write the registers (`0x102e0`-`0x102ec` with bit 31, `0x7400` first without bit 5, then with it), `0x1a354` bit 26 off, a pulse of `0x1a20c` bit 1, `0x914` = 1, then those that let frames
   in (`0x102c0`-`0x102cc`, `0x102f0`, `0x1803c`, `0x1869c`), `0x510c` bits 0-3 = 8, `0x10300` bits 8-9 off, `0x10384` = `0x32000`, wait for `0x5110` bit 0 to go
3. When the radio is awake (`radio_awake()` in `fw/radio.c`): the baseband kept its registers but was started again, and has forgotten what it measured itself, **which its registers do not show**
   - the offsets of the converters have to be measured again as after every start of the baseband. Without it one beacon out of twenty arrives
   - the filter calibration has to run again: `0x1a2d0` bit 16 = with the value in bits 3-7, found before; then bit 16 and bit 0 of `0x1a2c4`. Nobody has to wait for it. Without it everything seems to work, but with five times as many false detections
     (about 530 instead of 130 in 6 s), 92 instead of 96 % of the frames arrive, and TCP from the tablet has 80 instead of 94 Mbit/s
   - `0x1a2dc`-`0x1a2e8` and `0x1a300`-`0x1a33c` (carrier leak) hold anything: write them again, with bit 27 of `0x1a400` off meanwhile
   - the closed firmware also loads the noise floor again. It made no difference here
4. `0x18400`-`0x185ff`, where the MAC remembers whose frames have arrived (64 times address and number, then the bits), holds anything after power on. The closed firmware does not save it; we clear it

There are 746 registers in `0x10008`-`0x117f8`, `0x17000`-`0x170a8`, `0x18000`-`0x1878c`, `0x6000`-`0x66e8` and `0x7400`-`0x7450`. Not all in between may be touched, so the list is taken from the closed firmware during the build (`scripts/tables.py`). The microsecond
clock `0x1054` stands still while the radio sleeps: do not wait with it there.

What it brings, at the battery of the tablet with a dark home screen and a connection on 5 GHz, 28 December 2026 (the quietest fifth of each measurement, in turns, because Android's own work comes on top):

| | mA |
|---|---|
| only radio and processor rest (until now) | 171 |
| the chip sleeps, MAC and radio keep their power | 156 |
| and they are switched off | 152 |
| closed firmware, compared directly in four turns, with everything above done after waking up | 148 to 156 (ours: 144 to 148) |

Without a network: no driver 144, closed firmware 148, ours before 167.

**What it saves**, measured at the battery of the tablet with the screen off (4.1 V): the processor resting instead of looking all the time some 25 mA, the radio sleeping between the beacons some 50 to 100 mA; `t/current.sh` measures it.

**Watchdog**: `0x838` time in ticks of 1/32768 s, `0x840` = 1 starts it again, `0x830` = 6: interrupt 30, on level 4 (`EPC4` has the place). An old one is still pending when the firmware starts: clear it first (`INTCLEAR`).

**Giving up.** After an exception the ROM fills in a record of 60 words (0: version, 1: line or kind, 2: address, 3: address it could not use, 4...: registers), puts its address into `0x400804` and writes 1 to `0x8060`. That reaches the host as an
interrupt of the processor; ath10k writes the record to the log, resets the chip and loads the firmware again. The function at `[0x400124]` does the same for one's own reasons. Connected again after 7 s. Linux 7.3 can panic while doing this
(`ath10k_wmi_tx_beacons_iter()` uses `arvif->ar`, which is empty while the interface is set up again); that has nothing to do with the firmware.

**With an access point** (`fw/power.c`): after the time that the host gives (WMI `0x9002`, parameter 3, ms; `0x9001`: on or off) an empty frame with the sleep bit, then only every beacon that announces frames for everybody (DTIM). The
timestamp in the beacon tells when the next one is due. We wake up 1 to 3 ms before it; how early is adjusted by when it really comes.

**Loss of the access point.** The driver has `CONNECTION_MONITOR` set and does not look itself: without a word from the firmware it stays "connected" for ever. The word is WMI event `0xb001` (tag 48: vdev, reason 2). It does not need every beacon
either: we pass on those that have changed and every tenth.

## Not understood yet

- `0x20000` = `0x1000`, `0x20004` = `0x3fc0001`, `0x20010` = `0x1549` (bit 2 is set while the original works): unknown block, switched on after the baseband.
- Reading everything in `0x800`-`0xd00`, `0x1100`-`0x1400` and `0x5100`-`0x5140` blocks the bus afterwards. Which address does it is not known.
- The calibration of the transmitter (IQ and carrier leak), which matters for the fastest rates: the hardware's own calibration finishes, but its results are implausible. What is known:
  - The closed firmware (`0x9cffc0`) connects the transmitter to its own receiver, measures the carrier leak for each group of gain steps, then the IQ error with a test tone (`0x1a650` bits 12-21: `0x20`, or `0xa0` and `-0xa0`), then the same for the
    receiver, and switches on each correction only if its measurement worked: carrier leak `0x1a2d8` bit 30, IQ `0x1a650` bit 31, receiver `0x19898` bit 8 (address `0x2400` in `0x19894`) and `0x198dc` bit 0.
  - Carrier leak: values in `0x1a300`...; which one belongs to a gain step is in `0x1a2dc`, `0x1a2e0`, `0x1a2e4`, `0x1a2e8` (bit n of the four together: number for gain step n). The gain steps are at `0x500`... behind `0x1a7f0`/`0x1a7f4`, two in a word:
    bits 0-3 number of the correction, 4-9 gain, and the same from bit 10 on.
  - IQ: four tables of 16 values at `0x890`, `0x8d0`, `0x910`, `0x950` behind `0x19894`/`0x19898`, two signed numbers of 9 bits each. They can only be written and read back about 20 us after the baseband was stopped (`0x1a20c` = 0).
  - Without `0x198dc` bit 0 the IQ correction destroys everything above the slowest rate, and the baseband only starts reliably with it after a pulse of bit 1 of `0x1a20c`. Then it does no harm any more, but the tables have no effect either, even with
    large values. Something is still missing.
  - The numbers of the corrections in the table of gain steps belong to it: the closed firmware writes them (`0x9d5dd4`, `0x9d7404`) before it switches the IQ correction on. It also sets `0x1a644` and `0x1a650` for the correction.
  - Tried three times with what the closed firmware had measured on the same channel (5180 MHz, 80 MHz). First only the carrier leak, a phone next to the tablet, 470,000 frames: MCS 6 93.3 against 93.1 %, MCS 7 53.9 against 52.6 %. Then everything
    (leak, group numbers, IQ tables, both registers, all switched on) at 11 dBm: MCS 7 60 against 58 %. Then at 7 dBm, where the output stage does not spoil the signal: MCS 7 96 to 99 % with and without, MCS 8 6 to 14 %, MCS 9 never. **So it brings
    nothing that can be measured here**, and what had looked like a missing calibration was too much power, see [Transmit power](#transmit-power).
- About 300 register values that the original sets differently from the ROM: most make no measurable difference.
- Words 7, 8, 11, 12 and 56-63 of the send descriptor.
