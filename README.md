<!-- SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
SPDX-License-Identifier: Apache-2.0
softes664: ARINC 664 Part 7 End System -->
# softes664

softes664 is an ARINC 664 Part 7 End System in software, for an embedded board with an ARM
processor and its on-chip Ethernet controller, without an operating system.

ARINC 664 Part 7 is a standard for Ethernet networks in aircraft. Data travels on virtual links, each
with a largest frame size and a smallest time between two frames; this limits the delay. The End
System connects a computer to this network.

![The example in the viewer softes664-scope: the frames of three virtual links beside their times in the table](.github/readme/example.png)

## What it does today

- It checks a configuration table with the virtual links and the time of every frame. With a wrong
  table it sends nothing.
- It packs the messages of an application into frames and sends each at its time.
- It uses one network port at 10 or 100 Mb/s.

The software is developed for DO-178C, the standard for software in civil aircraft. The documents it
asks for, such as requirements, test procedures and review records, are written together with the code.
They are in a closed part of the project; a name such as `LLR-TX-020` in the source is the number of a
requirement there.

## Limits

Version 0.1.0 is the transmit part of an End System. Not there yet:

- It does not receive frames.
- It sends on one network. The code can send on the second, redundant network too, but the only board
  supported so far, the SABRE Lite, has one Ethernet port.
- There are sampling and queuing ports, but no SAP ports, and no ICMP or SNMP.
- You cannot describe a schedule by its order and distances, such as "VL 1 first, VL 3 right after it,
  VL 2 350 us later". You give the times of one short cycle; a script repeats it and builds the table.
- The timing values of the board are measured but provisional. The final ones need the receive part.

## What you need

- a SABRE Lite board (NXP i.MX6Q) with its power supply;
- a PC (x86-64) with Linux; the commands are for Debian and Ubuntu. To record the frames it needs
  Linux 6.12 or later (`uname -r` shows the version);
- in the PC a network card that stamps every received frame with its own clock. I checked Intel I210,
  I340 and I350: they work, and the capture agent of step 5 records with these three only. Without
  such a card the example runs, but you cannot record its frames;
- an Ethernet cable;
- a USB to RS-232 adapter and a null-modem cable with two female plugs, for the serial console.

## Try it

The example sends text on three virtual links, a frame every 2, 4 and 8 ms.

**1. Tools.** Download `arm-gnu-toolchain-15.2.rel1-x86_64-arm-none-eabi.tar.xz`, the compiler for
the board, from [Arm](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads). In the
folder of the download:

```sh
sudo apt install git make python3 picocom tftpd-hpa &&
mkdir -p ~/tools &&
tar -xf arm-gnu-toolchain-15.2.rel1-x86_64-arm-none-eabi.tar.xz -C ~/tools
```

**2. Build.** Get the code, build the example, write its table and copy both to the TFTP server, from
which the board loads them:

```sh
git clone https://github.com/softes664/softes664.git &&
cd softes664 &&
make APP=tx_example &&
python3 tools/tables/es_table_testdata/es_table_testdata.py build --example &&
sudo cp build/tx_example.bin build/tx_example_table.bin /srv/tftp/
```

**3. Connect.** Connect the board to the PC by both cables. Give the Ethernet port of the PC the fixed
address 192.0.2.1 with the mask 255.255.255.0. Open the serial console (8N1, Ctrl-A Ctrl-X
closes it); the adapter is usually `/dev/ttyUSB0`:

```sh
sudo picocom -b 115200 /dev/ttyUSB0
```

**4. Start.** Switch the board on and press a key in the console before the countdown ends. Type these
lines there, one after the other. Each `tftpboot` must end with a line that starts with
`Bytes transferred =`. If not, do not type `go`: press Ctrl-C, check the cable, the address of the PC
and step 2, and type the line again.

```
setenv ipaddr 192.0.2.2
setenv serverip 192.0.2.1
setenv netmask 255.255.255.0
tftpboot 0x11000000 tx_example_table.bin
tftpboot 0x10800000 tx_example.bin
go 0x10800000
```

The console shows a logo and then one line every second:

```
tx_example: started, sending until reset
tx_example: 00000812 messages written, 00000000 refused
```

If the table is damaged, the board sends nothing and waits until you switch it off:

```
### softes664 idle code=0x00000123 detail=0x00000000
```

The code names the broken rule, here a wrong checksum. All codes are in `core/include/es_config.h`.

**5. See the frames.** Install [softes664-scope](https://github.com/softes664/softes664-scope), the
viewer, and its [capture agent](https://github.com/softes664/softes664-scope/blob/main/docs/agent-service.md),
the service that records the frames, as their pages say. In `agent.toml` name the Ethernet port of step
3, with `end_system = "example"` and `network = "A"`.

While the board sends, open a second terminal in the folder softes664 and record five seconds:

```sh
softes664-scope capture --host unix:///run/softes664-scope/agent.sock \
    --table build/tx_example_table.bin --seconds 5
```

The last line begins with `wrote` and names the file. Open it with `softes664-scope view FILE`: it shows
each frame beside its time in the table. The recording begins about 2.5 seconds after the command: the
agent sets the speed of the port and waits until the link is up again.

**Change it.** The virtual links and the times are in
`tools/tables/es_table_testdata/es_table_example.py`, the messages in `apps/tx_example/main.c`. After a
change switch the board off, repeat step 2 from `make` on and then step 4. A wrong table is not written
and nothing is copied; the message says why.

## More

- Project site: <https://softes664.tarandevich.org>
- Questions and faults: <https://github.com/softes664/softes664/issues>
- Working on the code: [CONTRIBUTING.md](CONTRIBUTING.md)

## Licence

Apache License 2.0, see [LICENSE](LICENSE) and [NOTICE](NOTICE).

ARINC 664 Part 7 is the name of a standard of ARINC Industry Activities (SAE ITC). This project
is an independent implementation of that standard. It is not affiliated with, sponsored or
endorsed by ARINC, SAE ITC or any aircraft or equipment maker.
