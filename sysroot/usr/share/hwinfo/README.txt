Hardware Information 1.1.1 for rozOS
======================================
Author: Abu Hurairah
rozOS integration (built in since rozOS 0.38.12, kernel data: SMBIOS, EDID,
PCI subsystem IDs, drive rotation, USB root ports): rozOS project

Shows which hardware is in this computer: processor, motherboard, memory,
graphics, storage, displays, peripherals, ports, network, Bluetooth, audio.
It identifies hardware; it does not measure usage, temperatures or fans.
It only reads. It changes no setting, disk or driver.

It is part of rozOS: Start > System > Hardware Information, or type hwinfo.
Nothing to install. Its source is /usr/src/gfx/hwinfo.c; build it again with
  tcc hwinfo.c -lrozui -lrozgfx -lm -o hwinfo

Using it
--------
  Overview       one card for each kind of hardware; click it to open
  All hardware   everything in one list; click to fold or unfold
  Details        where each value came from, or why it is missing
  Refresh        look again, for example after plugging something in
  Copy report    everything as text, without network and Bluetooth
                 addresses

  Keys: Tab and Enter move and open, Page Up / Page Down scroll,
        F5 refresh, Esc back, Ctrl+C copy the report

  hwinfo --text      the same information in the terminal
  hwinfo --version   the version
  hwinfo -T          self-test; it should end with "0 failed"

What the words mean
-------------------
  Not available   rozOS gives programs no way to read this value.
  Unknown         the hardware, the firmware or a name list gave no usable
                  answer.
Nothing is guessed. Still "Not available": video memory (VRAM), the refresh
rate of the mode in use, other monitors, makers of Bluetooth devices.
Since 1.1 the motherboard, BIOS, memory modules, monitor, card brands, SSD or
hard disk, and free USB ports come from the firmware and the hardware.
"Usable memory" is a little less than what is installed.
1.1.1: SATA connectors are counted as SATA (not "other"), a Bluetooth chip
maker of "other" is not shown, and USB names lose trailing junk characters.

If something is wrong
---------------------
  Devices show only ID numbers, such as (1002:1234)
     The device is newer than the lists: replace pci.ids and usb.ids in
     /usr/share/hwinfo with newer copies (pci-ids.ucw.cz, linux-usb.org).
  Motherboard or memory show Unknown with "placeholder"
     The computer's maker did not fill these fields in its firmware.
  No Bluetooth devices are listed
     The rozOS Bluetooth service is not running. hwinfo does not start it.

Files
-----
  /usr/bin/hwinfo        the program
  /usr/src/gfx/hwinfo.c  its source
  pci.ids        names of PCI devices, version 2026.12.20
  usb.ids        names of USB devices, version 2024.03.18
  LICENSES.txt   licence of the two name lists
  README.txt     this text
