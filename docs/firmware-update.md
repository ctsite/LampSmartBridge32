# Firmware install and updates

The Firmware tab installs updates from the internet, or a file uploaded from the page ([http-api.md](http-api.md#firmware)). Two promises shape the design, as in KazeBridge32:

1. **Only firmware signed by the LampSmartBridge32 project is installed over the network**, whether downloaded or uploaded. Unsigned or modified images are refused, with no override, and the running version stays untouched.
2. **A bad update undoes itself.** If the new version can't reach Wi-Fi or start Bluetooth, the bridge goes back to the previous version without anyone touching it.

Serial flashing stays open (see [the licence note](#licence-note-gpl-30)).

## Mechanism

- **Two app slots**, `ota_0` and `ota_1`, plus `otadata` ([partitions.csv](../partitions.csv)). A new image goes into the slot that isn't running. The partition table is never rewritten by an update.
- **Signature check before switching slots.** The firmware is built with signed app images, checked on update only (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`, `CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT`), with the ECDSA scheme: on the classic ESP32 the RSA scheme needs chip revision 3. After the image is written, ESP-IDF checks it against the project's public key, built into the running firmware, before the boot slot changes. The page names the refusal: `unsigned` or `bad_signature`, told apart by the image's length (a signed image ends in a 68-byte signature block).
- **Image checks first.** The first bytes of an image must be a LampSmartBridge32 app (`not_firmware`) for the same chip (`wrong_chip`) and flash size (`wrong_build`), checked before anything is written.
- **Newer only, from the internet.** A downloaded release must be newer than the running version (`not_newer`), so an update server can't push a bridge back. An uploaded file may be any version.
- **Rollback.** A new image boots on trial (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`) and is kept once Wi-Fi is connected (when a network is saved) and Bluetooth has started, within 5 minutes. Otherwise, or after a crash or reset before then, the bootloader starts the previous slot again. The self-test task has 4 KB of stack; 0.1.0 leaves about 1.8 KB unused.
- **Downloads** use `esp_https_ota` with the common CA certificates of ESP-IDF's bundle, following up to 4 redirects. The image streams into the slot, so it never has to fit in RAM. On a classic ESP32 without PSRAM, with Wi-Fi and NimBLE running, a check against GitHub Pages took the lowest free heap from about 62 KB to 55 KB (2026-12-19, HomeKit and MQTT off).

The phases on the Firmware tab: Downloading (or Uploading) → Checking the signature → restart → the self-test → Now running.

## Release source

- The bridge reads one small file, `release.json`, from the address set at build time (`CONFIG_LSB_OTA_URL`). Official builds read `https://ctsite.github.io/LampSmartBridge32/firmware/release.json`, the project site's copy of the latest release. **Shipped firmware keeps that address**, so it must keep answering: if the site moves to its own domain, GitHub Pages redirects the old address, which the bridge follows.
- `release.json` has the shape of GitHub's release JSON, cut to what the bridge reads: `tag_name`, `name`, `body` (the release notes, shown as bullets: its `- ` lines) and `assets`, each with `name`, `browser_download_url` and `size`. It lists the app image only. A file of more than 16 KB is refused.
- The release workflow writes it (`tools/release.py release-json`) and attaches it to the GitHub release, with the image's address on GitHub. The Pages workflow (`.github/workflows/pages.yml`) runs after each release, copies the release's files to `firmware/<version>/` on the site and writes the site's `firmware/release.json`, pointing at the copy of the image (`tools/release.py site`), next to the web installer's `firmware/manifest.json` ([below](#first-install-from-the-browser)). A check and a download then each need one TLS connection to one host.
- An image is accepted over plain `http://` only when the release URL itself is `http://`, which only a custom build sets (the hardware tests below use one). Signatures are checked whatever the server.

## Release files

Each release on GitHub carries, with `<build>` = `esp32-4mb` (classic ESP32, 4 MB flash; `CONFIG_LSB_OTA_BUILD`):

| File | Contents |
|---|---|
| `lampsmartbridge32-<version>-<build>.bin` | The signed app. Updates install it, from the internet or uploaded |
| `lampsmartbridge32-<version>-<build>-factory.bin` | Every part merged into one image from flash offset 0, gaps filled with `0xFF`: for a first install with `esptool`, written at `0x0`. It covers `nvs` and `fctry`, so it erases the settings and the HomeKit pairing. The Firmware tab refuses it by name |
| `lampsmartbridge32-<version>-<build>-bootloader.bin` | The second-stage bootloader (at `0x1000`) |
| `lampsmartbridge32-<version>-<build>-partition-table.bin` | The partition table (at `0x8000`) |
| `lampsmartbridge32-<version>-<build>-ota-data-initial.bin` | The initial `otadata` (at `0x19000`), which boots `ota_0` |
| `lampsmartbridge32-<version>-<build>-flasher-args.json` | ESP-IDF's `flasher_args.json` with the file names above: the offsets |
| `SHA256SUMS` | Checksums of the files above |
| `release.json` | What bridges read, see above |

A bridge looks for its app by the whole name, never a prefix: the other parts start with the same name. The names are fixed from the first release, because shipped firmware looks for them.

## Making a release

1. Set the new version in `version.txt` (semantic versioning, `0.2.0`), and commit.
2. Tag the commit with an annotated tag named after the version, the release notes in its message, one `- ` bullet per line: `git tag -a 0.2.0` (first line: the version, then a blank line, then the bullets).
3. Push the tag: `git push origin 0.2.0`.

`.github/workflows/release.yml` checks that the tag is a bare version equal to `version.txt` and annotated, builds the firmware in the `espressif/idf` container pinned by `tools/sdk_versions.sh` (ESP-IDF and esp-homekit-sdk), signs it with the project key, checks the signature, stages the files (`tools/release.py assets`) and publishes the release with the tag's message as its notes. Pages follows and publishes the installer and the update source. A real update must be run on hardware before each release: from the previous version, through the Firmware tab.

## Signing keys

- The project key is ECDSA P-256, made on 2026-12-19. It lives in the repository secret `LSB_SIGNING_KEY_ECDSA` and in the maintainer's own copies; it never enters the repository (`/keys/` is git-ignored). **Lose it, and no official bridge can be updated over the network again**: they would need a new install over USB.
- Local builds sign with `keys/signing_key_ecdsa.pem` (`CONFIG_SECURE_BOOT_SIGNING_KEY`). Without the project key, put any key there (`espsecure.py generate_signing_key --version 1 --scheme ecdsa256 keys/signing_key_ecdsa.pem`): such a build installs over USB, and then accepts updates signed with that key only.
- CI builds of pushes and pull requests are signed with a throwaway key made for each run. Their images are for testing only. Release builds write the key from the secret, fail without it, and check the signature after the build.

## First install from the browser

The website has an install page, `install/` (and `zh-TW/install/`), modelled on KazeBridge32's: the board is plugged into a computer by USB, Connect is pressed, and [ESP Web Tools](https://github.com/esphome/esp-web-tools) flashes the latest release over Web Serial, then hands the bridge the Wi-Fi network over Improv.

- **One build, so no board reading.** KazeBridge32's page reads the board with esptool-js before installing, to choose between its 8 MB and 4 MB builds. LampSmartBridge32 has one build, a classic ESP32 with 4 MB of flash, so the page leaves that out. ESP Web Tools picks the build by chip family itself and refuses other chips (ESP32-S2, S3, C3, C6) before writing anything. A board with less than 4 MB of flash isn't detected: the page asks for 4 MB in its checklist.
- **Browsers.** Chrome or Edge on a computer, and Chrome on Android, where ESP Web Tools 10 talks to the board over WebUSB. Not iPhone or iPad. Other browsers see an explanation and a link to the esptool instructions on the same page.
- **The manifest**, `firmware/manifest.json`, is written by `tools/release.py site` from the release's `-flasher-args.json`, so no offset is written by hand. It lists the separate parts (bootloader at `0x1000`, partition table at `0x8000`, initial `otadata` at `0x19000`, the signed app at `0x20000`) with paths relative to the manifest, never the factory image: a merged image written from `0x0` would fill the gap over `nvs` and `fctry` and wipe the settings even when no erase was chosen. The app is the same signed image that network updates install, so a bridge installed from the browser takes later updates from the Firmware tab.
- **New install or update.** ESP Web Tools treats an install as an update, written without erasing, only when the board reports over Improv Serial the firmware name the manifest has: `LampSmartBridge32` (`CONFIG_LSB_FIRMWARE_NAME`; `tools/release.py assets` checks that the build's is the same). An update writes all four parts, so the bridge boots the new version from `ota_0` and keeps `nvs` (settings, lamps, HomeKit pairings) and `fctry` (the HomeKit setup code). Anything else is a new install, where the manifest's `new_install_prompt_erase` lets the person choose whether to erase the flash first. A board that already runs the manifest's version is offered no install, only ESP Web Tools' "Erase User Data".
- **Erasing** clears the settings, the lamps the bridge knows and the HomeKit setup code: the bridge makes a new code on its first start. The lamps must be paired again; with HomeKit on, the old bridge must be removed from the Home app and added again. The page says so after installing.
- **Improv Wi-Fi.** The firmware answers [Improv](https://www.improv-wifi.com/) over serial (`components/lsb_net/src/lsb_net_improv.c`), so right after flashing the installer asks for the Wi-Fi network and hands it over. The bridge joins and reports its address, and the installer's **Visit Device** continues setup on the home network with the admin password. The manifest gives a first start 30 seconds to answer (`new_install_improv_wait_time`). When the person skips that step, the bridge opens its setup hotspot as after any first start.
- **Served by the site.** ESP Web Tools is pinned in `tools/build_site.py` (version and the sha512 of its npm tarball, the same release as KazeBridge32's) and its web bundle and Apache-2.0 licence are copied into the deployed site's `assets/esp-web-tools/`; it is never committed. The parts sit on the site too, so the page loads nothing from another origin. The Pages workflow lays out the latest release and builds the site:

  | Path on the site | Contents |
  |---|---|
  | `install/`, `zh-TW/install/` | The install page |
  | `firmware/manifest.json` | ESP Web Tools' manifest |
  | `firmware/release.json` | The update source bridges read |
  | `firmware/<version>/` | The release's four parts and its factory image, under their release names |
  | `assets/esp-web-tools/` | ESP Web Tools' web bundle, with its licence |

  The committed install pages carry no release and say that none is out yet; the deployed ones offer the latest.

**With esptool instead.** The install page lists the files and commands. A new install writes the factory image at `0x0`, which erases the settings: `python -m esptool --chip esp32 write_flash 0x0 lampsmartbridge32-<version>-esp32-4mb-factory.bin`. An update that keeps them writes the four parts at their offsets, as the installer does.

Checked on 2026-12-19 on a NodeMCU-32S running 0.1.0 from `ota_1`: the four parts written at the manifest's offsets with esptool, as the installer's update writes them, booted 0.1.0 from `ota_0` with the settings and lamp kept. The page was checked in Chrome against a local copy of the deployed site: ESP Web Tools loads, the manifest's parts resolve, nothing comes from another origin.

## Licence note (GPL-3.0)

GPL-3.0 requires that people who receive the firmware on a device can install modified versions of it. Signature checking applies to **network updates only**: Secure Boot and flash encryption stay off, so anyone can flash their own build over USB.
