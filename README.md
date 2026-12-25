# PF1007 Photo Frame

**Your family photos, shown on your frame, straight from your own Synology.**

This free, open-source software replaces the software that came on the PF1007 digital picture frame. The frame shows a slideshow of photos from a shared album on your Synology storage box at home. You set it up and change things by touching the screen. You don't need to install an app or create an online account.

**Where to start**

- Just got a frame with the original software? See [Installing on a stock PF1007 frame](#installing-on-a-stock-pf1007-frame).
- Already have this software on your frame? Skip ahead to [What you need](#what-you-need).

![The slideshow with its controls showing](docs/screenshots/20t-tap-controls.png)
*Tap the middle of the screen to show the controls: previous, pause, and next.*

## Why switch?

- **Your photos stay with you.** The frame shows photos from the Synology shared album you choose. There's no photo-frame company's account, and your photos aren't uploaded to one.
- **The stock software connects to the manufacturer.** The software the frame came with (called AiMOR) contacts the manufacturer's internet server. This software doesn't.
- **Few outside connections.** The frame uses your Wi-Fi and your Synology. It also contacts an internet time server to set its clock, Synology's connection service (QuickConnect) to reach your Synology from your home network, and GitHub to look for software updates.
- **Open source.** The code is public, so anyone can check what it does. It's licensed under the [GNU General Public License, version 2](LICENSE).

## Installing on a stock PF1007 frame

If your frame already runs this software, you can skip this section.

Installing replaces the frame's original software. Before anything is replaced, the installer saves a full backup of the original software onto the card, so you can go back if you ever need to.

**You'll need**

- The PF1007 frame, with its power adapter.
- A microSD card. The installer file is about 1.2 GB, and the card also has to hold the backup of the frame's original software. If the card is too small, the frame will say so. A 32 GB card is a safe choice.
- A computer with a card reader, and a free program that writes disk images to cards, such as Raspberry Pi Imager or balenaEtcher.

**Steps**

1. **Download the installer.** On the project's [Releases page](https://github.com/PixnBits/pf1007-frame/releases), download the file `pf1007-sd.img`.
2. **Write it to the card.** Open your card-writing program, choose `pf1007-sd.img`, choose the microSD card, and write it. This erases whatever is on the card.
3. **Put the card in the frame.** Make sure the frame is off, then insert the card into the frame's card slot.
4. **Turn the frame on.** The installer starts by itself and first backs up the frame's original software to the card. Leave the frame plugged in and don't remove the card. The screen says you don't need to touch anything, and if the power goes off, you can turn the frame on again with the card in and it carries on where it stopped.
5. **Choose to install.** When the backup is done, the screen asks **"Install PF1007?"** and explains that the original software will be replaced. Tap **Next**, then press and hold **Install…** for 3 seconds. On the **"Install now?"** screen, tap **Yes, install now**. (If you choose **Not now** instead, nothing is changed.)
6. **Wait for it to finish.** The screen shows the installation in 8 steps. Keep the frame plugged in, with the card in.
7. **Remove the card.** When the screen says **"PF1007 is installed"**, hold the power button until the screen goes dark, take out the card, then turn the frame on.
8. **Keep the card somewhere safe.** It holds the backup of the original software, and it can bring that software back.

The frame now starts with a welcome screen. Continue with [Setting it up the first time](#setting-it-up-the-first-time).

If the installer stops and shows a message starting with **E-** and a number, leave the card in and see the [Releases page](https://github.com/PixnBits/pf1007-frame/releases) or ask the person who shared this project with you.

## What you need

- A PF1007 frame with this software installed. If it still has the original software, follow [Installing on a stock PF1007 frame](#installing-on-a-stock-pf1007-frame) first.
- Your Wi-Fi name and password. The frame works with 2.4 GHz and 5 GHz Wi-Fi.
- A **Synology** storage box (called a NAS) running **Synology Photos**, with a **shared album link**. If someone else looks after the Synology, ask them for the link.
- **Google Photos isn't supported.** Photos have to come from Synology Photos.

## Setting it up the first time

The welcome screen says setup takes about 5 minutes. There are three steps:

1. **Choose your Wi-Fi.** Tap your network, type the password on the screen keyboard, and tap **Connect**.
2. **Add your photos.** Type the Synology shared album link, and its password if it has one. If you don't have a link yet, you can continue and add one later. Until then the frame shows sample photos.
3. **A few choices.** Choose how often the photo changes, whether photos are shuffled, brightness, and colors. Or tap **Skip, use these** to keep the defaults.

The last screen shows what the frame is connected to while it copies your photos. Tap **Start slideshow** when it lights up.

## Everyday use

| To do this | Do this |
|---|---|
| See the next photo | Tap the **right** side of the screen, or swipe |
| See the previous photo | Tap the **left** side of the screen, or swipe |
| Show the controls (previous, pause, next) | Tap the **middle** of the screen |
| Pause or resume the slideshow | Show the controls, then tap the pause (or play) button |
| Open **Settings** | Put **two fingers** on the screen and hold for 3 seconds |
| Turn the screen off or back on | Press the power button briefly |
| Open the frame menu (Settings, Restart, Turn off) | Hold the power button for about 2 seconds |

Out of the box, the photo changes every minute and photos are shuffled.

Sometimes a small label appears on the slideshow. **No Wi-Fi** means the frame lost its Wi-Fi connection. **Can't reach Synology** means it couldn't reach your Synology; your saved photos keep showing. **Sample photos** means it's showing the built-in pictures until your own arrive.

## Adding and removing photos

Photos come from a **shared album** in Synology Photos. The frame keeps its own copy of the album, so the slideshow keeps working even if the Synology is briefly unreachable. It checks the album for changes about every 15 minutes.

![The screen for adding a Synology shared album link](docs/screenshots/06a-synology-form.png)
*Where you type the shared album link.*

**Get the link.** In Synology Photos, share the album and copy its sharing link. It looks like `https://yourname.quickconnect.to/mo/sharing/` followed by a short code. The frame has no paste, so you'll type it on the screen. Type it exactly: capital letters matter.

**Add photos.** Put them in the shared album in Synology Photos. They appear on the frame after its next check.

**Remove photos.** You manage photos in Synology Photos, not on the frame — the frame is read-only and can never change or delete anything on your Synology. To stop showing a photo, remove it from the shared album in Synology Photos (your original stays in your Synology library), and it will drop off the frame on the next check.

**Add or remove a whole album.** Hold two fingers on the slideshow to open Settings, then tap **Photo sources**. Tap **Add a source** to add an album, or tap an album to see its details or remove it. When you remove an album, you choose whether the photos it already copied stay on the frame. You can use more than one album.

## Changing settings

Hold **two fingers** on the slideshow for 3 seconds to open Settings.

![The Settings screen](docs/screenshots/30-settings-portrait.png)
*Settings. When the frame stands upright, all the options fit on one screen; sideways, they're on two pages.*

| Setting | What you can change |
|---|---|
| **Photo sources** | Add or remove Synology shared albums |
| **Wi-Fi** | Switch to a different Wi-Fi network |
| **Slideshow** | How often the photo changes (from 5 seconds to 1 day), shuffle on or off, and captions: Off, Briefly (the album name and date show for a few seconds after each change), or Always |
| **Screen & colors** | The "Screen off at night" schedule (Scheduled or Never), brightness (Auto, Low, Medium, High), and colors (Auto, Room, Day, Night) |
| **Rotation** | Landscape (sideways) or Portrait (upright). Automatic, which follows how the frame is turned, is available only if the frame's tilt sensor is working |
| **Time zone** | Your time zone |
| **Clock format** | 12-hour or 24-hour time |
| **About & updates** | The software version, free space, when photos last synced, and updates |
| **Restart or reset** | Restart the frame, reset it to first-time setup, or turn it off |

Changes are saved as soon as you make them. Tap **Done** to go back to the slideshow. Settings also close by themselves after 2 minutes without a touch.

## Updates

The frame can update its own software. To see or change how, open Settings, then **About & updates**.

![The About & updates screen](docs/screenshots/32-settings-about.png)

Choose one of three options:

- **Automatic**: the frame checks once a day and installs updates overnight. This is the default.
- **Ask first**: the frame checks once a day, and an update installs only when you tap **Install and restart**.
- **Off**: the frame doesn't check by itself. It checks only when you tap **Check for updates**.

The frame only installs updates that are digitally signed by the project, so it rejects software that has been tampered with. During an update the frame restarts and is back in a few minutes. Leave it plugged in. Your photos and settings are kept.

If an update doesn't start properly, the frame switches back to the previous version by itself and tells you on the About & updates screen. It won't try that version again.


## For developers

Build, test, and architecture notes are in [CONTRIBUTING.md](CONTRIBUTING.md). See [LICENSE](LICENSE) for the license.

The sha256 of the current pf1007-ui and pf1007-timeset binaries is not published.
