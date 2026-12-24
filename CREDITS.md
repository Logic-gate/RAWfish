# Credits and lineage

## Human written

RAWfish-ir is written and maintained by Mad_Dev and/or Ric9k with AI assistance,
every change reviewed and tested on the device.
RAWfish-ir is modelled on RAWfish (itself a fork of Jolla Camera): it takes
RAWfish's logic and the look of its interface, without copying its code.
Thanks to mad_dev, who unlocked the RAW on the JP2.
Thanks to Jolla too, who opensourced the camera.
Thanks to IvanV (Ivan Vojtko, ProCam), for the idea of a vibration at the
shutter and at a change of type.


## Images

The nine cards of the Rolapoid filter (`android/data/rolapoid/`) are the paper
borders, reworked, of scans of instant photos; nothing of the photos
themselves is kept:

- `card-1` to `card-8`: Fotios Photos, on Pexels (photos 3021192, 4981742,
  5017862, 5808274, 7704908, 10172146, 15212997, 28492641), Pexels License
  (https://www.pexels.com/license/);
- `card-9`: Sichen Xiang, on Unsplash (photo 79Qnbh9fZek), Unsplash License
  (https://unsplash.com/license).

These images are under those licences, not under RAWfish-ir's.


## LLM generated

- **RAWfish** (a Jolla Camera fork by its maintainer, Camera2 on the Jolla
  Phone 2) is the reference for the app's layout and components: the caption
  header and four-column control deck, the cycle buttons and value wheels,
  the swipe-down settings menu and the gallery swipe, the Camera2 mode names,
  the capability-derived wheel values, and the SF2P/SF2M frame-and-events
  protocol between the engine process and the viewfinder, whose format
  RAWfish-ir follows (reimplemented, not copied). `docs/UI-NOTES.md` ("vs RAWfish") says what RAWfish-ir deliberately
  does differently. RAWfish is BSD-3-Clause.
- **Jolla Camera** (Jolla Ltd., Open Mobile Platform LLC, Jolla Mobile Ltd),
  BSD-3-Clause, is RAWfish's base and therefore the origin of that design
  lineage; its license text is kept in `LICENSES/Jolla-Camera-BSD-3-Clause.txt`.
- The Jolla system shutter icon (`image://theme/icon-camera-shutter`) is
  provided by Sailfish OS at runtime and is not part of this repository.

In short: the logic and the look are RAWfish's, the code is new. No source
file of Jolla Camera or RAWfish is copied into RAWfish-ir: the engine
(`android/`, `sailfish/`) and the app (`app/`) are written from scratch, with
AI assistance, and tested on a Jolla Phone 2. The whole of RAWfish-ir is
BSD-3-Clause (`LICENSE`).

