/* Labels and help of the combined menu on the 5D4. The settings keep their own names (saved files,
 * scripts and the USB tools use those); this is only what the pages and the help window show.
 * label 0: the setting's own name. A help text here replaces the setting's own; lines a setting
 * makes up while running are still added. */

struct pg_text { const char * menu, * entry, * label, * help; };
static const struct pg_text pg_texts[] = {
    /* SHOOT: exposure, color and look */
    { "Expo", "ISO", 0, "ISO speed, also in steps Canon does not offer. Q shows the analog and the digital part. The digital part should be 0." },
    { "Expo", "Shutter", 0, "Shutter speed in fine steps. Movies also show the shutter angle." },
    { "Expo", "Aperture", 0, "Aperture of an electronic lens." },
    { "Expo", "Auto exposure", 0, "Sets shutter, aperture and ISO along curves you choose. Keep the shutter button half pressed for a moment. Q opens the curves." },
    { "Shoot", "Exposure match", 0, "Save an exposure, then change something: it shows the shutter speed or ISO that makes the picture as bright as before. It sets nothing by itself. Photo mode M." },
    { "Shoot", "Motion freeze", 0, "Suggests a faster shutter speed to stop motion, and the ISO that goes with it, at the same aperture. You set both by hand." },
    { "Expo", "White Balance", "White balance", "Color temperature in kelvin. Q opens shift, single channels, and a one-time adjustment from the Live View picture." },
    { "Expo", "Picture Style", 0, "Canon's Picture Style. Q opens sharpness, contrast, saturation, and a separate style for recording." },
    { "Expo", "Auto Lighting Optimizer", "Auto Lighting Optim.", "Canon's automatic brightness and contrast. Not available in every shooting mode." },
    { "Overlay", "Film simulation", 0, "Film looks for JPEG photos, Canon movies and Live View. RAW photos and RAW video stay as they are. Hold SET and turn the dial to change the look, tap SET to see the original. Q opens film stock, strength, grain and motion faults." },

    /* SHOOT: HDR and ND */
    { "Shoot", "HDR+ / Night Sight", 0, "Merges the last handheld burst into one clean RAW photo. Hold the shutter button in continuous drive, with RAW and manual exposure. Q opens Night Sight, number of shots and quality. Your photos are kept." },
    { "Shoot", "HDR range", 0, "Plans a bracket between two shutter speeds. Save the first and the last speed, then step through the shots. You release the shutter. Photo mode M, fixed ISO." },
    { "Shoot", "HDR shot plan", 0, "Plans 3, 5 or 7 shots around a center exposure. Set each shutter speed and shoot by hand. Keep ISO, aperture and light the same, and turn Canon's AEB off." },
    { "Shoot", "HDR next shutter", 0, "The shutter speed for the next shot of the HDR shot plan. Q sets it. Start Photo sequence first." },
    { "Shoot", "HDR prompts", 0, "After each photo, shows the shutter speed for the next one of the HDR shot plan." },
    { "Shoot", "ND exposure", 0, "Shutter speed with a gray filter: save the exposure without the filter, then choose the strength of the filter." },
    { "Shoot", "ND by duration", 0, "The filter strength you need for a wanted exposure time. Save the exposure in ND exposure first." },

    /* SHOOT: photo tools */
    { "Shoot", "Silent Picture", "Silent picture", "Takes RAW pictures from Live View without moving the shutter." },
    { "Shoot", "Burst monitor", 0, "Frame rate and buffer of the last burst, from Canon's file counter. Q for details." },
    { "Shoot", "Canon Bulb Timer", "Bulb timer", "Canon's own timer for exposures longer than 30 s. SET opens duration and delay. Q starts one picture after you leave the menu." },
    { "Shoot", "Shot continuity", 0, "Save the settings of a shot, and later see which of them have changed. Nothing is set by itself." },
    { "Shoot", "Photo sequence", 0, "Counts the photos of a bracket or timelapse and shows how far you are. Q sets the goal and starts. It does not release the shutter." },
    { "Shoot", "Sequence cues", 0, "Shows progress and the next target of the Photo sequence in photo Live View." },
    { "Shoot", "Series review", 0, "Checks a finished Photo sequence: missing HDR steps, changed settings, exposure range." },

    /* SHOOT: timelapse */
    { "Shoot", "Timelapse plan", 0, "Interval and duration give the number of shots and the length of the clip. Set Canon's interval timer to the same values by hand." },
    { "Shoot", "Interval cues", 0, "A timed signal for releasing the shutter by hand. Q sets it up and starts it." },
    { "Shoot", "Exposure ramp", 0, "Exposure targets for day to night timelapses, from start over middle to end. Q opens them. You set each target by hand." },
    { "Shoot", "Ramping options", 0, "Exposure, focus and white balance changes between keyframes during ML's intervalometer." },
    { "Shoot", "Timelapse review", 0, "The running timelapse so far: clip length, time remaining, spacing, largest exposure step." },
    { "Shoot", "Post Deflicker", "Post deflicker", "Writes a small file next to each photo that makes RAW converters show all of them equally bright." },

    /* SHOOT: movie */
    { "Movie", "Canon HDR movie", 0, "Canon's HDR movie. Needs 1080p IPB at 25 or 29.97 fps, with Highlight Tone Priority and Canon Log off." },
    { "Movie", "Canon REC monitor", 0, "Data rate, buffer and card time while Canon records. Turn it on before recording. Q shows the last clip." },
    { "Movie", "Shutter planner", 0, "The shutter speed for a wanted shutter angle, and a check for flicker with 50 or 60 Hz light. Q can lock the angle in movie mode M." },
    { "Movie", "Scene watch", 0, "Watches the Live View picture for motion, light changes and steady periods. It does not start recording." },

    { "Movie", "Long movies", 0, "Canon movies run until you stop them or the card is full, instead of ending after 29:59. Q sets when a new file starts. Not for High Frame Rate." },
    { "Movie", "Sharpening", "Canon sharpening", "Off: Canon movies are not sharpened, whatever the Picture Style says. It changes when Live View starts. Not for RAW video." },

    /* RAW */
    { "RAW video", CANON_FORMAT, "24.00p in Canon", "Canon's own screen, for 24.00p. It also has MOV or MP4, movie size and High Frame Rate, which are in Movie rec quality too." },
    { "Movie", "RAW video", 0, "Records RAW frames to an MLV file with Canon's record button. Turned on by the codec RAW in Movie rec quality." },
    { "Movie", "Two-card RAW", 0, "Records one clip to both cards at once: 2304x1296, 14-bit, 25 fps, no sound. Copy the RAW4K folders of both cards into one folder on the computer." },
    { "Movie", "High speed RAW clip", 0, "A very short RAW clip at Canon's High Frame Rate, kept in memory and then saved. Turn High Frame Rate on and RAW video off first. Set Canon's photo quality to RAW only for the longest clip." },
    { "Movie", "Long-row RAW take", 0, "A test clip in 4K 25p with wider rows, 12.5 frames per second, kept in memory and then saved. Restart the camera before the next one." },
    { "Shoot", "Long-row RAW take", 0, "A test clip in 4K 25p with wider rows, 12.5 frames per second, kept in memory and then saved. Restart the camera before the next one." },
    { "RAW video", "Card Spanning", "Use both cards", "Writes one RAW clip to both cards at once, for more speed." },
    { "RAW video", "RAW card", "RAW goes to", "Where RAW video goes: one card, both cards, or a computer over USB. If the card is missing or full, the other one is used. 6656x4472 always goes over USB." },
    { "RAW video", "Frame rate", 0, "Every Canon frame, or every second one for half the data. The full sensor sizes always run at 23.976 fps." },
    { "RAW video", "RAW standby", 0, "Gets lossless RAW ready while Live View is idle, so that recording starts at once." },
    { "RAW video", "Time left", 0, "Shows how long the card lasts for 1080p RAW, from the size of recent frames." },
    { "RAW video", "Sound", 0, "Sound in 1080p lossless RAW, 48 kHz. Stereo needs a stereo microphone and is experimental. Restart the camera when you change from mono to stereo." },
    { "RAW video", "Audio monitor", 0, "Level meter for the sound of RAW video. Q also shows the peak and the longest quiet part of the last take." },
    { "RAW video", "Slate and markers", 0, "Scene, shot and take numbers saved in each RAW clip. A button can set markers while you record." },
    { "RAW video", "Take controls", 0, "Stops 1080p RAW after a set time or after lost frames. Q also shows the report of the last take." },
    { "RAW video", "Pre-record", 0, "Keeps the last frames before you save. The first press of REC gets it ready, the second saves, the third stops. 1080p lossless only." },
    { "RAW video", "Pre trigger", 0, "Saves the Pre-record frames by itself on motion, on focus, or on a sudden flash. 1080p lossless only." },
    { "RAW video", "Rec trigger", 0, "Starts and pauses RAW recording with the shutter button half pressed." },
    { "RAW video", "RAW histogram", 0, "Exposure tools from the real RAW data of 1080p RAW. Guide shows how much brighter you can go." },
    { "RAW video", "FHD review", "1080p review", "Plays 1080p RAW clips in Live View. Choose a clip with Q, then close the menu. Press the shutter button halfway to leave." },
    { "RAW video", "Playback", 0, "Plays the last RAW clip." },
    { "Shoot", "Creative modes", 0, "Makes one picture from your newest lossless 1080p RAW clip: smooth motion, light trails, double exposure, focus stack and more. Q opens the looks. The DNG is saved next to the clip." },
    { "RAW video", "HDR+ output", 0, "Merges the frames of a short 4K RAW take: one DNG photo, or a second, cleaner clip." },
    { "RAW video", "Canon video", 0, "Whether Canon also records its movie during 1080p RAW. Only with 16-bit. Both together need a faster card." },
    { "RAW video", "Crop factor", 0, "How much closer the chosen RAW size looks than the full sensor. Only shown, not set." },
    { "RAW video", "Card warm-up", 0, "Writes to the card before recording, so that slow first writes do not cost frames." },
    { "RAW video", "Adaptive writes", 0, "Fits the size of each write to how full the buffer is." },
    { "RAW video", "Write while recording", 0, "Writes a 4K take to the card while it records. OFF keeps it in memory and writes afterwards. 1080p always writes while recording." },
    { "RAW video", "Frame buffers", 0, "How many RAW frames wait in memory for the card. More bridge longer card pauses." },
    { "RAW video", "Extra RAW buffer", 0, "More memory for frames while the card is busy. Set Canon's photo quality to RAW only: with RAW+JPEG about 330 MB less is free." },
    { "RAW video", "Spare memory", 0, "Borrows up to 104 MB that Canon leaves free during 1080p RAW, about 38 frames. Canon gets it back at once if it asks." },
    { "RAW video", "LJ next take", "Fewer bits next take", "Q lowers the bit depth for the next take if the card was too slow for the last one." },
    { "RAW video", "Huffman advice", "Compression advice", "Writes to the log how much smaller 14 and 12-bit clips could be. It never changes a recording." },
    { "RAW video", "Profile LJ92", "Time the recorder", "Writes the timing of the first 384 frames and of each card write to RAW4K.LOG. 1080p lossless." },
    { "RAW video", "Profile batch", "Frames per write", "With Time the recorder: the most frames in one card write." },
    { "RAW video", "Clip timing", 0, "Real frame rate, frame gaps and lens reports of the last RAW clip. Q for details." },
    { "RAW video", "Log settings", 0, "Writes exposure and mode changes during a 1080p RAW take to RAW4K.LOG." },
    { "RAW video", "Verify LJ92", "Check lossless", "Checks frames before they are saved, and leaves out damaged ones. Results go to RAW4K.LOG." },
    { "RAW video", "Verify RAW copy", "Check 16-bit frames", "Compares three rows of each 16-bit 1080p frame after copying. Results go to RAW4K.LOG." },
    { "RAW video", "Test capture RAM", "Test RAW capture", "Captures 1080p for 10 s without saving a clip, and logs the timing. Needs 14-bit, with Sound and Pre-record off." },
    { "RAW video", "Test LJ92 RAM", "Test RAW compression", "Captures and compresses 1080p for 10 s without saving a clip. Needs 14-bit, with Sound and Pre-record off." },

    /* FOCUS */
    { "Focus", "MF Confirm", "MF confirm", "Shows in Live View when a manual lens is in focus. Turn the ring through the focus point: the box turns green at the sharpest point. Q opens size, tolerance and beep." },
    { "Focus", "Focus marks", 0, "Stores two focus distances, A and B. Then turn the ring by hand to get back to them. Zooming, changing the lens or leaving Live View clears them." },
    { "Focus", "Focus preset", 0, "Saves the Focus sequence, and brings it back later. Use the same lens and focal length." },
    { "Focus", "Focus travel", 0, "Guides a focus pull by hand to a mark or to the next stack step. The lens motor stays off." },
    { "Focus", "Focus sequence", 0, "A list of focus distances with times. In movie Live View it tells you when to turn the ring, and how far." },
    { "Focus", "Pull rehearsal", 0, "Practice a focus pull between marks A and B. White shows the time, green the lens. Q sets the duration." },
    { "Focus", "Depth of field", 0, "Near limit, far limit and hyperfocal distance for the lens in Live View. The values are estimates." },
    { "Focus", "DOF Settings", "Depth of field display", "Circle of confusion and formula for the depth of field shown on the Live View screen. The Depth of field page has its own." },
    { "Focus", "Stack guide", 0, "Works out the focus steps for a stack from marks A and B. You turn the ring and shoot. Photo Live View." },
    { "Focus", "Stack auto-next", 0, "Stack guide goes to the next step after each photo." },
    { "Focus", "Focus Patterns", "Focus patterns", 0 },
    { "Focus", "DotTune AFMA", "DotTune AFMA", "Finds the AF microadjustment for a lens. Focus by hand on a test target in Live View first, then leave the camera still for about 2 minutes. Q opens the scan." },
    { "Focus", "OVF focus log", "Viewfinder focus log", "How fast and how often autofocus locks with the viewfinder. Press the shutter button halfway and let go. Q shows the numbers." },

    /* SETUP */
    { "Prefs", "Config options", "ML settings files", "Saving ML's settings, presets, and going back to the defaults." },
    { "Prefs", "Card settings", 0, "The card Canon uses after the camera is turned on." },
    { "Shoot", "Image file naming", 0, "Prefix and number of photo files, and the folder number. Experimental." },
    { "Debug", "File Manager", "File manager", "Shows, copies and deletes files on both cards." },
    { "Prefs", "Lens Info Prefs", "Lens display", "Units for the focus distance, and the 35 mm equivalent of the focal length." },
    { "Prefs", "Customize Menus", "Customize menus", "Hide settings you do not use, or add settings to My Menu. SET changes a setting between shown, My Menu and hidden. Select this row again when done." },
    { "MCP", "MCP USB writes", "Computer control", "Lets a computer on USB change settings and files on the camera. It is kept after a restart." },
    { "MCP", "MCP confirm next", "Allow next step", "Allows the next protected step of the computer." },
    { "MCP", "MCP confirm each", "Ask for each step", "Every step that can delete or overwrite something needs Allow next step first." },
    { "Prefs", "USB mode", 0, "What the USB connection does: PTP for programs such as EOS Utility, or one of ML's own modes." },
    { "Prefs", "Ask USB mode", 0, "Asks for the USB mode when a cable is plugged in." },
    { "Prefs", "USB card writes", 0, "Whether a computer may change files on the cards in ML's USB modes." },
    { "Help", "Press " INFO_BTN_NAME, "INFO button", "INFO shows the help of the selected setting. The main dial and the arrows move the text. INFO or MENU closes it." },
    { "Help", "Press Q / PLAY", "Q button", "Q opens the settings behind a row that ends with >. On other rows it goes to the next group." },
    { "Help", "SET / main dial", "SET button", "SET opens the list of choices, or changes the setting. For numbers, the arrows change the value and SET ends." },
    { "Help", "Key Shortcuts", "Key shortcuts", 0 },

    /* DISPLAY */
    { "Overlay", "Global Draw", "Global draw", "Main switch for histogram, waveform and focus aids on the screen. They show in 1080p 25p Live View while not recording." },
    { "Overlay", "Histogram", 0, "Distribution of brightness, with a warning for clipped colors. Needs Global draw." },
    { "Overlay", "Waveform", 0, "Brightness from left to right across the picture. Needs Global draw." },
    { "Overlay", "LCD aid", "Focus/exposure aid", "One aid at a time: focus peaking, false color, zebras, spot meter, vectorscope or zoom. Q opens limits and focus point. 1080p 25p Live View, not while recording." },
    { "Overlay", "Shutter angle", 0, "Shows the shutter angle in 1080p 25p Live View. Set it in Shutter planner." },
    { "Overlay", "Cropmark guides", "Movie and photo guides", "Dotted guides: safe areas, CineScope, golden ratio, passport portrait. Q chooses them." },
    { "Overlay", "Movie framing", "Movie aspect ratio", "Corners for a movie format such as 2.39:1 in normal 1080p and 4K Live View. RAW sizes can differ." },
    { "Overlay", "Photo grid", 0, "Thirds, golden ratio or crosshair in photo Live View." },

    /* MODULES, DEBUG */
    { "Scripts", "Show console", "Show script console", "Shows the text output of scripts on the screen." },
    { "Debug", "Shutter Count", "Shutter count", 0 },
    { "Debug", "Lens info", 0, "What the lens reports: name, focal length, ID and serial number." },
    { "Debug", "Free Memory", "Free memory", 0 },
    { "Debug", "Image buffers", 0, "Size of the Live View picture in memory." },
    { "Debug", "Show console", "Show ML console", "Keeps ML's text output on the screen after the modules are loaded." },
    { "Debug", "Screenshot - 10s", "Screenshot in 10 s", "Saves the screen to the card after 10 seconds." },
    { "Debug", "Dump ROM and RAM", 0, "Saves a copy of the camera's firmware and memory to the card, for developers." },
    { "Debug", "Dump image buffers", 0, "Saves the Live View and RAW pictures in memory to the card, for developers." },
    { "Debug", "Benchmarks", 0, "Measures card and memory speed. Q opens the tests. Card tests write large temporary files." },
};

/* settings that are somewhere else already, or that belong to the old ML menu */
static const struct pg_item pg_hidden[] = {
    /* Movie rec quality has these */
    { "RAW video", "Resolution" }, { "RAW video", "1080p format" }, { "RAW video", "RAW card" }, { "RAW video", "Huffman table" }, { "RAW video", "Frame rate" },
    { "RAW video", "Crop factor" }, { "Movie", "RAW video" },
    { "Help", "SET at startup" }, { "Help", "or Zoom In" },
};

static const struct pg_text * pg_text(struct menu * menu, struct menu_entry * entry)
{
    for (int i = 0; menu && i < COUNT(pg_texts); i++)
        if (streq(pg_texts[i].entry, entry->name) && streq(pg_texts[i].menu, menu->name))
            return &pg_texts[i];
    return 0;
}

static int pg_is_hidden(struct menu * menu, struct menu_entry * entry)
{
    /* the sizes of the old crop5d4 module are in Movie rec quality too; shown only while it is on, so that it can be turned off */
    if (streq(menu->name, "Movie") && streq(entry->name, "Crop mode"))
        return entry->priv && !*(int *) entry->priv;
    for (int i = 0; i < COUNT(pg_hidden); i++)
        if (streq(pg_hidden[i].menu, menu->name) && strstr(entry->name, pg_hidden[i].entry) && strlen(entry->name) < strlen(pg_hidden[i].entry) + 4)
            return 1;
    return 0;
}
