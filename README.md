# Agon firmware update utility
The Agon firmware update utility is able to flash MOS / VDP firmware from files on the SD card on any Agon, without using any cables.

## Requirements
This utility needs at least MOS version 1.03. If you are still running an older MOS version, please see this legacy [utility version](https://github.com/envenomator/agon-flashlegacy).

Flashing VDP firmware from a file on the SD card, requires a programmed VDP that has OTA (Over-the-air) functionality built in. This is available in Console8 VDP 2.0.0+ and Quark VDP 1.4RC3+ firmware versions. Once a compatible VDP is present in the system, new VDP versions can be flashed using the flash utility. 

## Installation
1. Make sure to create a **mos** directory on the microSD card, if it's not already present.
2. Place the [flash.bin](https://github.com/envenomator/agon-flash/releases/latest/download/flash.bin) in the **mos** directory
3. Place the firmware files in the **root** directory of the microSD card:
    - MOS firmware - default filename 'MOS.bin' (download [latest](https://github.com/AgonConsole8/agon-mos/releases/latest/download/MOS.bin) version)
    - VDP firmware - default filename 'firmware.bin' (download [latest](https://github.com/AgonConsole8/agon-vdp/releases/latest/download/firmware.bin) version)

## Usage

```console
Usage: FLASH [all | [mos <filename>] [vdp <filename>] | batch] <-f>
```

| **Option** | **Function**                                                                                                                                                                                                                                                                     |
|:----------:|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
|     all    | flash all firmware, using the default filenames 'MOS.bin' for MOS firmware, 'firmware.bin' for VDP firmware                                                                                                                                                                      |
|     mos    | flash mos firmware, with optional filename                                                                                                                                                                                                                                       |
|     vdp    | flash vdp firmware, with optional filename                                                                                                                                                                                                                                       |
|    batch   | used to batch-flash an Agon system using the command in autoexec.txt. In order to facilitate headless flashing, the utility beeps during the flashing sequence (1 for startup, 2 for completing VDP firmware, 3 for completing the MOS firmware) and waits at completion forever |
|     -f     | skips asking the user to verify firmware CRC codes and is set by default using the batch command                                                                                                                                                                                 |

## Verified VDP update for the Olimex bench

The BENCH-024 development commands require production R06 EMOS with the
onboard VDU route and the matching VDPlet receiver. The phase runner starts
each command at the Legacy CLI with printer mirroring disabled. These commands
return to MOS and leave reboot to the operator.

```text
flash vdp-status STATUS.DAT
flash vdp-stage IMAGE.BIN WRITE.DAT TRANSACTION SLOT BYTE_COUNT SHA256
flash vdp-activate WRITE.DAT SELECT.DAT
```

Use a fresh output filename for each command. The transaction is a nonzero
value written as eight hexadecimal digits. Byte count is decimal and SHA-256 is
64 hexadecimal digits. Stage writes the inactive slot and returns the VDP's
before and verified-after snapshots in `WRITE.DAT`. Activation accepts that
same receipt only while the verified transaction is live on the same VDP
boot. It changes the configured boot slot and saves the before and after
snapshots in `SELECT.DAT`. Each command writes a companion `.DAT.log` file.
The ordinary `flash vdp` command retains the stock update behavior.

## Scripted FLASH with runner-controlled reset

The Olimex runner loads the `flashproof.bin` MOSlet at `&0B0000` and invokes
one of these commands. The operation ID is 16 lowercase hexadecimal digits.
Size and CRC are eight lowercase hexadecimal digits. SHA-256 is 64 lowercase
hexadecimal digits. `SLOT` is `0` or `1`.

```text
RUN &0B0000 script-write OP vdp IMAGE.BIN SIZE CRC SLOT
RUN &0B0000 script-write OP mos IMAGE.BIN SIZE CRC
RUN &0B0000 script-select OP SLOT SIZE SHA256
```

The write commands compare the SD file's header, length and CRC32 with the
expected input before starting a write. The VDP commands require a running
receiver that supports the host-controlled updater. Selection hashes the
image already present in the requested inactive slot before changing OTA
selection. A successful VDP command returns to MOS and reports the selected
slot through the EMOS foreground gateway and P4 status relay. A MOS write
reports its written-ROM CRC through the existing `FLASHMOS1` console receipt
and waits in RAM. After recording success, the Pi pulses RTS and verifies
the new boot. These development commands require a separately qualified
bench packet and receiver. The interactive FLASH commands remain available.

## Scripted return to the other slot with the stock VDP updater

`RUN &0B0000 script-switch` sends the ordinary unlock and alternate-slot
commands through MOS. The VDP selects the slot opposite its running app
and restarts the ESP32. The runner checks that app1 is active before
dispatch and independently verifies app0 and its installed image after
the switch. The command sends no firmware image.

`FLASHSW1` reports used and intact stack bytes in hexadecimal. The
sample covers command preparation through unlock, before switch dispatch.

## Upgrade process workflow
This workflow outlines the update process, depending on your specific current MOS/VDP version:
![process](assets/update_process.png)

## Target firmware versions
Any MOS / VDP version can be flashed.

Because literally ANY version can be flashed, please be mindful going back to older versions. The Pleistocene may not have a wall-outlet to charge your time travel device. Take an extra battery pack with you and study the [upgrade workflow](#upgrade-process-workflow) to get back.

## Disclaimer
Having subjected my own gear to this utility many hundreds of times, I feel it is safe for general use in upgrading the MOS firmware to a new version.
The responsibility for any issues during and/or after the firmware upgrade, lies with the user of this utility.

## If all else fails
Did you also update your VDP firmware, after updating the MOS? Weird things may happen if both are far apart.

And even then; stuff breaks, things happen. Yeah, wonderful, but what if after whatever happened, you have bricked your AgonLight? Take a deep breath, and have a look at [this](https://github.com/envenomator/agon-recovery) utility to perform a *baremetal* recovery.
