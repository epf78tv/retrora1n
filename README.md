# retrora1n

Build, install, and tethered-boot iOS 6.1.4 (10B350) on **iPhone 7 (`iPhone9,1` / `D10AP` and `iPhone9,3` / `D101AP`)**.

Forked from [Skeuse](https://github.com/KiwiOnGit/Skeuse).

I made the necessary patches and adaptations to get it running on the iPhone 7. (Using AI.)

> **Warning:** Installing erases all data on the phone. Every reboot requires a tethered boot from DFU.

## Requirements
- iPhone 7 (`iPhone9,1` / `D10AP` or `iPhone9,3` / `D101AP`)
- macOS with Xcode Command Line Tools (`xcrun`, `codesign`, `hdiutil`)
- Python 3.10+
- 20 GiB free disk space

The script will automatically download the IPSWs for you, although if you already have them or prefer to download them elsewhere, copy them to this path:

- `iPhone_7_10.2.1_14D27_Restore.ipsw — iPhone 7 (iPhone9,1 / iPhone9,3), iOS 10.2.1 (14D27)`
- `iPhone5,1_6.1.4_10B350_Restore.ipsw — iPhone 5 (iPhone5,1), iOS 6.1.4 (10B350)`

- ./inputs/ipsw

## Roadmap
- Linux support will be added eventually
- Baseband will be added eventually, probably supporting 4G/VoLTE via a shim or modification.

## Usage
Download using the green "Code" button in the repo to download the code zip and extract it.

Double-click **retrora1n.command**:
- Press **1** to build and verify the custom IPSW.
- Press **2** to install (put the phone in DFU when prompted).
- Press **3** to boot after installation and every time the phone reboots.

## Newer WebKit in Safari (optional)
Safari can use [Web Port](https://lululab.net) (WebKit 7624, a third-party package). With the iPhone booted and `iproxy 2222 22` running, run `tools/push_webport.sh`, then open Safari.

## Credits
Thanks to everyone who made this project possible!

### Skeuse contributors
- KiwiOnGit
- erhoof
- nickshanks347
- TJDownchurch

### Tools
- turdus_merula team (turdusra1n)
- checkra1n team and downstream contributors (pongoOS)
- LukeZGD (Legacy iOS Kit)
- libimobiledevice (irecovery)
- axi0mX (checkm8)
- Jay “Saurik” Freeman (Cydia, and Substrate)

### Skeuse Extras
- Victor Lobe (Veteris)
- Karen “akemi” (AppSync Unified)

## AI usage disclosure:
Project is made with AI, although it is very stable, i verified and tested extensively.
If you're not okay with this, don't use this project.
(Side note: I hate AI projects that have overcomplications, this is simple and not spaghetti code, so if anyone wants to fork or contribute to it, it's clean code.)
