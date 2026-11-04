# Help

What people most often need to know. The same topics are under **Help** in every version of hacBrewPackLZ: in the **...** menu in Windows, under **H** on the home screen, in the menu at the top on Android, and in the **+** menu on the Switch.

## A game won't start

Compressed games need **firmware 12.0.0 or newer** on the Switch, and **sigpatches**. Without them, the console says the game is damaged, or asks for a system update.

An official update installed over a compressed game stops it starting, as an update only fits the original game it was made for. On the Switch, the list says so on that game. Remove the update with the tool you install games with, or compress the original game together with the update (see [Updating a game](#updating-a-game)).

If it's neither, [report the problem](#reporting-a-problem), with the game's name and the error code the console shows.

## Updating a game

A compressed game is a new copy of the game, with any update it had already made part of it. A new official update can't go on top of it.

1. Keep the original game file, the one you compressed.
2. Get the new update as a file.
3. Give both to hacBrewPackLZ together:
   - **On a PC or phone:** add both and press **Compress**, then install the new compressed game. Or press **Send to Switch** and install them from the Switch app.
   - **On the Switch:** put both on the SD card, or share them from a PC, and compress them from **Game files**.

The new compressed game takes the place of the one installed. Your save data stays.

To stop the console downloading updates by itself, turn off **Auto-Update Software** in the Switch's **System Settings**, under **System**.

## Missing keys

"The key area key for generation ... is not in your keys" (or "in the keyset") means your keys are older than the game: newer games need keys from newer firmware.

1. Update the console's firmware.
2. Run Lockpick_RCM again.
3. Use the new `prod.keys`: beside the program on a PC, chosen again on Android, and at `sdmc:/switch/prod.keys` on the Switch, where Lockpick_RCM puts it.

On the Switch, a game that wanted keys is tried again each time the app opens.

## Missing tickets

"Needs a title key" or "personalized ticket" means the game's ticket isn't there. Most games need one to be read.

- Use a copy of the game that has its ticket. Most dumping tools have an option to include it.
- On the Switch, a game you bought has its ticket on the system it was bought on: sysMMC or emuMMC. Open the app there.

## Games that barely shrink

Many newer games are already packed tightly, or keep most of their data where this kind of compression doesn't reach. **Analyze** works out each game's saving before anything's done, and games under the **minimum saving** in the options are left unticked, so no time is spent on them.

## Sending games to the Switch

1. On the PC or phone, press **Send to Switch**.
2. On the Switch, open hacBrewPackLZ, on the same Wi-Fi. The games come up on **Game files**.
3. Tick them and press X. They're compressed as they're installed, so there's no need to compress them first.

From Windows, a USB cable works too, with the WinUSB driver for the Switch, which [Zadig](https://zadig.akeo.ie) installs. From a Mac, Linux or a phone, use Wi-Fi.

## Where things are

- **Compressed games** go beside the originals, ending in `[LZ4].nsp`, unless the options say somewhere else. On the Switch, saved NSPs go in `sdmc:/hacBrewPackLZ`.
- **Settings** are in `%APPDATA%\hacBrewPackLZ` on Windows, inside the app on Android, and in `sdmc:/switch/hacBrewPackLZ` on the Switch.
- **The Switch app's log** is `sdmc:/switch/hacBrewPackLZ/log.txt`.

## Reporting a problem

Use **Report a problem**, under **Help**. It makes a report of what happened: the version, the system, the settings, the games on the list and what the app said. None of your keys are in it, whatever happened.

- **Windows, Mac and Linux:** it's saved on your desktop as `hacBrewPackLZ report.txt`.
- **Android:** it's shared with whatever you choose, such as mail.
- **Switch:** it's saved as `sdmc:/switch/hacBrewPackLZ/report.txt`.

Then post it, with what you were doing, as a [new issue on GitLab](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/issues/new). That needs a GitLab account. Screenshots help too. Never post your `prod.keys` or any key, only the report.
