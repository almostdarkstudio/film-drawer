# Film Drawer

Film looks for Sony cameras that run PlayMemories Camera Apps. Shoot as normal; each JPEG is
converted in the background with the film look you picked. Your originals are never changed.

By Almost Dark Studio: https://almostdarkstudio.com

**Free and open source (MIT).** If you enjoy it, a donation is welcome: https://ko-fi.com/R6I02B7OBL

> Developed and tested on the **Sony a7R II**. One user has run it on the original **a7** (slower there). Other
> bodies that run PlayMemories apps (a6000, a6300, a6500, a7 II, a7S II, RX100 III-V and others) may work but have
> not been tested. Use at your own risk.

## What it does
- 44 looks in 8 groups: Kodak negative, Cinema, Fuji & Agfa negative, Fuji simulations, Slide,
  Instant, Specialty (Metropolis, Aerochrome-style infrared), Black & white. Film grain per look,
  sized to the photo and with its own grain in each colour layer;
  CineStill 800T is tuned against real scans, with a tight red-orange halation around lights; 50D has a gentler one.
  **Almost Dark**, in Cinema, is the studio's own low-light look, Vision3 500T as it looks once graded for a film:
  shadows that fall away into black while the subject keeps its light, golden lamplight, soft highlights and a faint warm glow round bright lamps at night. By day it is balanced as if through an 85 filter, as tungsten film is on a film set, so skin stays warm.
  **Colour Ortho**, also in Cinema, keeps Rollei Ortho 25's tones and a little of the photo's own colour: reds and
  oranges go dark, shadows inky, whites stay muted, firelight turns amber, with coarse black-and-white grain.
- Shoot inside the app. The conversion runs in
  the background (about 20 s to a minute per photo on an a7R II: see [Why it takes time](#why-it-takes-time)). When it is done,
  "Developed" and the film's name show for a moment. A quick review of each photo in its look is in Controls (off by
  default).
- **Film mode** (MENU > Film mode): load a roll of one film, 24 or 36 frames, and shoot it like film. The film, grain,
  base style and size are fixed for the roll, there is no review, and PLAY is off. When the roll is finished (or you
  rewind it), it is developed and the whole roll comes back at once. You choose the film before you shoot, not after,
  and with nothing to check on the back you stay with what is in front of you.
- Mark your **favourites** (MENU > Favourites) and they become the first group.
- Browse any photo on the card (photos show as shot, or as converted if done in the current look), turn
  the wheel to see a look on it, and convert it. Or view your converted photos
  (the camera's own playback cannot show them) and delete the ones you don't want: PLAY.
- Converted files go to a folder of the day the photo was taken, `FILMDRAW\<date>\<TAG><number>.JPG` (for example
  `FILMDRAW\20261126\P4002097.JPG` = DSC02097 in Portra 400), and in Film mode to one folder per roll
  (`FILMDRAW\ROLL0001\`). EXIF is kept. Up to 0.57 the folder was the camera's (`FILMDRAW\100MSDCF\`): those stay
  where they are.
  (Up to 0.34 the folder was `FILMLUT`. The app still shows what is in it, and never moves it.)

## Installing
Film Drawer is installed the same way as any other PlayMemories app on these cameras, with
**Sony-PMCA-RE** (https://github.com/ma1co/Sony-PMCA-RE):

1. On the camera, set **USB Connection** to **MTP** (Setup menu).
2. Connect the camera to your computer and start Sony-PMCA-RE (`pmca-gui`, or
   `pmca-console install -f FilmDrawer-<version>.apk`).
3. In the GUI, open **Install app**, choose **Select an apk**, pick `FilmDrawer-<version>.apk`, and press
   **Install**. Keep the cable connected until it says the task completed.
4. On the camera: **Menu > Application > Application List > Film Drawer**.

Check the download first: `SHA256SUMS.txt` lists the APK's checksum.

## Controls
| | Shoot mode | Browse mode |
|---|---|---|
| Wheel / Up / Down | After OK: change look (a card shows your last photo in that look). Otherwise they leave the look alone; the wheel can change ISO (Controls > Wheel) | Change look (converted photos: change photo) |
| Left / Right | After OK: jump to the previous / next look group. Otherwise nothing (Right is the camera's ISO button) | Previous / next photo |
| Front dial | Aperture (A/M/P), or shutter speed (Controls > Dials) | Change look (converted photos: change photo) |
| Rear dial | Shutter speed (S/M), else exposure compensation, or aperture (Controls > Dials) | Previous / next photo |
| Fn | Base style: Standard / Neutral / Camera settings | Switch between all photos and converted photos |
| C1 | JPEG size in the app: M / S / L, with your camera's megapixels | |
| EV dial (a7R II) | Exposure compensation follows the dial | |
| C2 | Grain: Auto (per look) / Off / Low / Medium / High | Same |
| C3 | Press: next focus mode. Hold (about half a second): the camera's focus magnifier, then hold again for the closer step and again for off; the arrows move around while magnified. In MF and DMF, turning the focus ring also opens it, and it closes 2 s after you stop | Zoom in (about 2.5x) on the centre; the arrows move around, C3 again zooms out. Changing photo zooms out |
| OK | Choose a look; OK again (or half-press) when done. It also ends by itself after 8 s | Convert this photo (converted photos: show / hide help) |
| Trash | **Controls**: the list below, with Move focus point first | All photos: the original / the look. Converted photos: delete (asks first; only the converted copy, never the original) |
| PLAY | Your converted photos, newest first (Fn: all photos). Not in Film mode | Back to shooting (or half-press) |
| MENU | Menu: look, grain, B&W filter, white balance, format, **Film mode**, **Controls**, **Favourites**, photos, about, **Exit application** | Same |

**Menu** (MENU): what changes how your photos look. Look, Grain, and:
- **White balance**: **Film** (the default since 0.65), **Film (full)** or **Camera** (the photo as your camera balanced it).
  Real film has a fixed balance: 3200 K for the tungsten films (CineStill 800T, Vision3 500T, Almost Dark), 5500 K for
  the colour negatives, CineStill 50D, Vision3 250D, the slide films and the instant films. A daylight film goes amber under lamps, 800T goes blue at dusk and
  in daylight. **Film (full)** gives the whole cast, as on the film itself. **Film** gives what a lab scan of it looked
  like: labs took most of the cast out of negatives (two thirds here), so Portra under lamps stays golden, and little
  out of slides; instant film had no lab, so it keeps nearly all of it. It is worked out when
  converting, from the white balance your camera chose for each photo (with the camera on Auto white balance), so it
  also works for photos taken before you opened the app. The camera's own setting is never changed. Sony a7R II only
  for now (other cameras keep their own white balance). Black and white, the Fuji simulations (camera modes), Kodak
  2383, Eterna and the creative looks keep the camera's. Almost Dark is balanced by day as if through an 85 filter.
- **B&W filter**: None (the default), **Yellow (8)**, **Orange (21)**, **Red (25)** or **Green (11)**, a coloured filter on
  the lens for the black and white looks, as photographers use them: yellow darkens a blue sky a little, orange more
  and smooths skin, red turns a blue sky nearly black and makes skin and red things light, green lightens foliage.
  Exposure is opened up for the filter, so greys keep their brightness. Colour looks ignore it. **Infrared** is already
  shot through a deep R72 filter (the full infrared effect); red, orange and yellow there let in more visible light, so
  progressively less of the effect: a softer sky, less glowing leaves. While a filter changes the look in use, the top
  bar shows a dot in its colour after the grain; colour looks show nothing.
- **Format**: **35mm (3:2)** (the default: the whole frame), **4:3**, **6x4.5**, **6x6**, **6x7**, **6x9** or **XPan**
  (65 x 24, panoramic). The converted photo is cut to the format's shape, centred. The viewfinder shades what will be
  cut away, and the corner marks or the rangefinder lines sit on the format's frame. The 120 formats (6x4.5 to 6x9) also
  look as from their larger negative: finer grain and a tighter halo round lights, so 6x9 differs from the whole 3:2
  frame although it has the same shape. 4:3 and XPan are on 35 mm film and keep its grain. Each photo is cut to the
  format set when you took it; your original JPEG is never cropped. Photos converted later from All photos use the
  format set at that moment.

**Controls** (Trash while shooting, or MENU > Controls): how the camera works.
- **Move focus point**: the arrows move it, OK or half-press keeps it, Trash goes back to the earlier focus area.
- **Focus area**: Wide, Center or Flexible Spot. The box turns green when focus locks.
- **Focus**: AF-S / AF-A / AF-C / DMF / MF, those your camera has (the AF/MF-AEL button does not work in the app). Your
  own choice is put back when you leave. Lock-on AF and Eye AF are not available.
- **ISO**, **Dials** (which one is shutter speed) and **Wheel** (Off or ISO while shooting; while you choose a look after OK, it changes the look either way). The full button list is in Controls > What buttons do.
- **JPEG size** (also C1) and **Base style** (also Fn): the size the camera shoots at, and the camera style under the look.
- **Quick review**: Off (the default), 2 s or 4 s: each photo shown in its look just after you take it.
- **Viewfinder**: **Corner marks** (the default: four thin marks just inside the corners of the picture, small ticks at
  the thirds and a centre cross, as engraved on an old camera's focusing screen; they change nothing in the photo), **Clean** (none) or **Rangefinder 1.2x**, in the style of a Leica M: the finder window's rounded corners,
  thin warm bright lines round the centre of the picture. You see what is
  about to come into the frame round the lines. Photos taken this way are converted cropped to the lines (about a 40 mm
  frame on a 35 mm lens; on an a7R II about 29 MP), with grain as from the same negative printed larger. Your original
  JPEG is never cropped, and photos converted later from All photos keep the whole frame.
- **What buttons do**.

Each converted photo's description (EXIF, shown as caption or title by most photo apps) says which look made it,
with its B&W filter and format if any, for example "Tri-X 400, Red (25), 6x6". The a7R II leaves room for 31 characters
there; on a camera that does not, it is left as it was.

**Send to phone** (C1 in your photos): the camera starts its own Wi-Fi network and a small web page of your converted
photos, so you can save them on a phone without Sony's app (which cannot see them: they are outside DCIM).
1. Press C1 while looking at your photos. The screen shows a network name, a password and an address.
2. On the phone, join that Wi-Fi network. If the phone warns that it has no internet, choose to stay connected.
3. Open the address shown on the camera in the phone's browser (it ends in `:8080`). Your converted photos are
   there, newest first; tap one for the full photo, then save it (long-press, or share).
4. Any button on the camera stops it and goes back. The camera stays awake while it is on.
The page only shows the converted photos, never anything else on the card, and only while this screen is open. A
full photo takes a few seconds.

**Favourites** (MENU > Favourites): Left / Right for the group, Up / Down for the look, OK to mark or unmark it. Once
you have marked one, Favourites is the first group, so Left / Right reaches it while choosing a look; after your last favourite
the wheel carries on into Kodak. Each look also stays in its own group.

**Film mode** (MENU > Film mode): Film mode On, the Film, and Roll length (24 or 36). The roll starts with your next
shot, in the film chosen then; from that shot on the film, grain, base style and JPEG size stay as they were, and the top
bar shows the frame count (`CineStill 800T · 14/36 · M`). There is no quick review, PLAY and All photos are off, and the
photos convert out of sight. At the last frame the roll goes to the lab and this menu opens, to choose the next film or
turn Film mode off. Once all its frames are converted the roll is developed ("Developed CineStill 800T · 36 frames") and
is in PLAY, in its own folder. **Rewind & develop** (OK twice) finishes a roll early. Turning Film mode off with frames on
the roll asks whether to develop them now (OK) or keep the roll for later (Left / Right). A burst uses one frame per
photo, as a motor drive does. The camera's own playback still shows its original JPEGs.
Which film to load for the day ahead: see the [Film Guide](https://almostdarkstudio.com/film-guide/) and its
[cheat sheet](https://almostdarkstudio.com/film-guide/cheat-sheet/).

**Deleting a converted photo** (PLAY, then Trash): the app asks first, with Cancel chosen. Up, then OK, deletes it. Trash
again, MENU, PLAY or a half-press cancels. Only the converted copy is deleted, and the app warns you if the original is
no longer on the card. The app never deletes originals: use the camera's own playback for those.

While shooting, the bottom bar shows the exposure on the left and the battery level on the right (amber at 15% and
below), since the app covers the camera's own display.

The camera's mode dial sets the exposure mode as usual (P/A/S/M). Everything on Fn, C1 and C2 is also in the menu, for
bodies without those buttons. To leave the app: MENU > Exit application (photos still
converting carry on next time).

## The looks
In menu order (your favourites, if you mark any, come first). The app opens on Portra 400 the first time, then on the look you used last.

| Group | Looks |
|---|---|
| Kodak negative | Portra 400, Portra 160, Portra 800, Gold 200, UltraMax 400, ColorPlus 200, Ektar 100 |
| Cinema | Almost Dark, Vision3 500T, Vision3 250D, CineStill 800T, CineStill 50D, Kodak 2383 Print, Fujifilm Eterna, Colour Ortho |
| Fuji & Agfa negative | Fuji 400H, Fuji Pro 160NS, Reala 100, Superia 400, Superia 1600, Fujicolor C200, Agfa Vista 200, Agfa Ultra 100 |
| Fuji simulations | Classic Chrome, Classic Negative |
| Slide | Kodachrome 64, Ektachrome E100, Ektachrome 100VS, Provia 100F, Astia 100F, Velvia 50 |
| Instant | Polaroid 669, Polaroid SX-70, Fuji FP-100C |
| Specialty | Lomo Metropolis, Aerochrome |
| Black & white | Tri-X 400, Ilford HP5, T-Max 400, Delta 3200, Acros 100, Pan F Plus 50, Rollei Ortho 25, Infrared |

## Your camera settings
While you shoot in Film Drawer, the app sets a neutral base so the looks come out consistently:
Creative Style Standard (or Neutral) with contrast and saturation 0, DRO off, and your chosen JPEG
size, focus mode, focus area and (for CineStill) sharpness. The looks are applied to the JPEG, so if your camera is set
to RAW only, the app shoots RAW+JPEG while it is open. It saves your own settings first and is designed to put
them back when you leave the app with MENU > Exit application, or the next time you open it if the
camera was switched off. Please check your settings the first time. Choose
"Camera settings" (Fn) to leave your Creative Style alone. RAW files are never affected.

## Why it takes time
The camera makes its own JPEGs in an instant because it has a dedicated image processor for it. Apps can't use that
processor. Film Drawer runs on the small general-purpose one that also runs the menus: four cores from 2015, without the
number-crunching extensions a phone has. Per core it is roughly 50-80 times slower than a desktop PC, which does the same
work in well under a second.

For every photo, all 18 million pixels (JPEG size M) go through these steps:
- **Read the photo back.** The camera's JPEG has to be unpacked again, and that can only be done on one core.
- **The look**: the film's colour and tone, pixel by pixel.
- **Grain**: made fresh for each photo, in each colour layer, at the size of that film's grain. This is the biggest
  single step, because real grain is not a simple noise overlay.
- **Glow** (CineStill 800T, "Almost Dark", Aerochrome and a few others): first a map of where the lights are, then the
  glow spread around them. This is why those looks take longest, especially at night with many lamps.
- **Save** a new full-quality JPEG, and a preview for the camera's screen.

On an a7R II at JPEG size M, that comes to about 20-25 s for black and white and Ektachrome, 25-40 s for most colour
looks, and 40-45 s for the looks with glow, up to a minute for a night shot full of lamps. Larger photos take longer,
and JPEG size S is quicker.

You don't have to wait: keep shooting, and photos queue and convert one after another. If you leave the app or the
camera turns off, unfinished photos carry on the next time you open it. All that work uses battery, so carry a spare.
Speed-ups are only kept if the photo comes out exactly the same: the look comes first.

## Known limits
- **"Live view failed" (a7):** after viewing photos, the live view sometimes did not come back on an original a7. 0.48
  changed how it starts, but that is not confirmed there yet. If it happens: half-press to try again, or MENU > Exit
  application and open the app again. Please report it with `FILMDRAW\HANG.TXT`.
- Lock-on (tracking) AF, Eye AF, the Zone and expanded focus areas, and the camera's own custom buttons and dial settings
  do not work in the app.
- RAW files already on the card without a JPEG cannot be converted.
- The film balance (MENU > White balance: Film) reads the white balance the camera records in each photo, known for the
  a7R II only: on other cameras the looks use the photo as the camera balanced it (so CineStill 800T goes less blue in
  daylight than real film). It works from what Auto chose; with a manual white balance it works from that setting.
- Previews (on the camera and in the photo file) do not show the grain; the photo itself does.
- If your camera keeps contrast, saturation and sharpness separately for each Creative Style, your own values for Standard
  and Neutral may be left at the app's (not confirmed). If you have changed those two styles, please check them.
- On an original a7, a 24 MP photo takes a minute or more to convert.

## Problems
- If the app freezes or crashes it writes `FILMDRAW\HANG.TXT` or `FILMDRAW\CRASH.TXT` on the card.
  Please include that file, your camera model and the app version (shown in the help) in a bug report.
- For detailed logs, create an empty file `FILMDRAW\DEBUG.TXT` on the card. The app then also writes
  `LOG.TXT` (conversion timings), `FOCUS.TXT`, `KEYS.TXT`, `TRACE.TXT` and `PARAMS.TXT`. Delete it to turn them off again.

## Removing
Camera: **Menu > Application > Application List > Application Management > Manage and Remove**.
Leave Film Drawer normally (MENU > Exit application) first, so your camera settings are back. Converted photos in
`FILMDRAW\` stay on the card.

## Acknowledgements
- Chris Gampat, The Phoblographer, "Exclusive: I Hacked a Sony a7 With AI to Do What Sony Took Away" (16 October 2026):
  https://www.thephoblographer.com/2026/10/16/exclusive-i-hacked-a-sony-a7-with-ai-to-do-what-sony-took-away/
  - the article that started this project.
- Sony-PMCA-RE by ma1co (https://github.com/ma1co/Sony-PMCA-RE), which makes installing apps possible, and
  OpenMemories-Framework for documenting the camera's Sony APIs.
- The Archive.org PlayMemories Camera Apps collection (https://archive.org/download/sony-playmemories-camera-apps).
- libjpeg-turbo; the RawTherapee Film Simulation Collection (Pat David, Pavlov Dmitry, Michael Ezra); EmulsionPresets.

## Licences
Film Drawer: MIT (`LICENSE`). Bundled libjpeg-turbo and the film looks have their own licences
(`NOTICE`, `LOOKS-LICENSE.txt`). This software is based in part on the work of the Independent JPEG
Group. Film and product names are trademarks of their owners, used only to describe the look each
LUT approximates; Film Drawer is not affiliated with or endorsed by them, or by Sony.
