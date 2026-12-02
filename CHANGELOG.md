# Changes

Newest first. Each release's page on [GitLab](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases) has its downloads.

## 1.5.7, 2026-12-02

- **Ticks stay yours:** once you tick or untick a game yourself, the app stops ticking games on that list by itself, and games that turn up later come in unticked. **Worth it only** hands ticking back to the app: Y on the Switch, as before, and now the arrow beside the tick box at the top of the list in the Windows app, T on the home screen and the tick button on Android.
- When a job compresses a game together with its update, the app says first that a later update may need the original game, so keep its file. If a later update can't go in, its row now also says what to do.
- Switch fixes: with Game and DLC in one file off, a damaged DLC is remembered too, so its file isn't written and deleted again after each launch; saving only a DLC's file beside a game's copy counts only the DLC's room; with **Once a file is installed** set to Delete it, a file holding several games' updates is deleted only once everything in it is installed.
- Windows app, home screen and Android fixes: Remove takes off a game listed as its compressed copy, which used to come back; a game Check finds damaged still says so back on the list.

## 1.5.6, 2026-11-28

- Switch: when the system stops letting the app reach the SD card partway through (2001-0123), the app opens the card again and carries on, where before nothing more could be saved until it was opened again. If that doesn't work either, the message about what couldn't be saved says the SD card stopped answering, and Report a problem still sends what the app did up to then.

## 1.5.5

- Switch: **Check the SD card**, under Help in the + menu, finds fake cards and parts of a card that fail, and says how fast the card really is. It writes about 1 GB, plus 1 MB for each GB free, and deletes it all afterwards.
- Switch: while it works, the app keeps 2% of the SD card and of the console's memory free. A job that would go below that says the card is nearly full first, and **Go on anyway** keeps only 64 MB free, for that job. A game not analyzed yet counts as its size plus 1%, and messages about room give that figure.
- Switch: when something it has just written comes back damaged, the job stops there and says to check the card.
- **File names:** Version can be Readable, the version the game shows, as in `[v1.0.2]`. Number is still where it starts. On the command line it's `--versioninname`.
- Switch fixes: a game whose new home menu entry the console turns down keeps its old one; renaming, fixing, removing and checking go ahead on a low battery; the last log is kept as `log before.txt`.

## 1.5.4

- Switch: when games are installed but missing from the home menu, as after the console's list of them was damaged and made again, the app says how many, and **Bring them back** puts each one back with its update and DLC.

## 1.5.3, 2026-11-23

- Writing never fills the SD card or a disk: it stops with 64 MB still free, and the game stays as it was.
- When a game and its update don't read back right together, the app says which it is and what to do: the game is damaged, the update is, or the update is for a different copy of the game.
- Switch: installing a compressed copy from a PC reads the file only once, checking it as it's written, so big games install much faster.
- Switch: installing over a game the system archived leaves the console's list of what's installed right.
- Windows app, home screen and Android: a compressed copy's row counts its DLC in how much smaller it is, as Details and the Switch do. The bar for what a game saves is in the app's own colour again.

## 1.5.2, 2026-11-18

- Every compressed game is analyzed for what compressing it again would save, whoever made it. This app's copies made at the chosen level or higher are done without being read.
- A game its developer or another tool compressed is listed, but only compressed if you tick it, as its updates would then need the original game.
- File names: tick which parts a name has (title ID, version, how many DLC, [LZ4]), with an example underneath. Names can say how many DLC a file holds.
- Rename the file and Rename ticked give this app's copies the names the setting gives.
- This app's copies are recognised by what's inside them, whatever their files are called.
- Windows app: Look inside and Details scroll with the bar, the wheel and the keys.
- A copy's file parts start their data at the same place as Nintendo's, so NSZ and XCZ files made from it read everywhere.

## 1.5.1, 2026-11-16

- Game and DLC in one file, a new setting, on to begin with: a game's DLC go into its new file. Turned off, each DLC gets a file of its own.
- No DLC is left out: one that can't be made smaller is saved as it is.
- Games compressed by 1.5.0 stay done, and ticking one puts its DLC into its file.
- Switch: games holding more than one program compress again.
- Sending games to the Switch no longer freezes the Windows app, the home screen or Android partway through.

## 1.5.0, 2026-11-15

- Smaller games: what a game holds more than once is stored once.
- Each game says what it's sure to save, and Thorough analysis reads every game in full before anything is compressed. To do and Done say what's worth it, and why.
- An update installed over a compressed game, or given with it, is made part of it, usually without the original game.
- The Android app. Details, Look inside, Check for damage, Help and Report a problem in every version.
- Switch: an overview of the space you can free, game cards, and safer writing to the SD card.

## 1.4.3, 2026-11-03

- Switch: Restart now opens the new version after an update.
- Switch: with compression off, only the settings that apply are shown. Opened as an applet, from the album, it says how to get all of the memory.

## 1.4.2, 2026-11-03

- Switch: the home menu comes straight back when the app closes.
- Switch: a game that would come out larger says so, in red.

## 1.4.1, 2026-11-03

- Switch: what you ask for comes first, before a list that's still coming up, and nothing waits on a PC that isn't answering.
- Switch: safer writing while a game is installed.

## 1.4.0, 2026-11-03

- The Switch app, in beta: it compresses installed games, and installs game files compressed, from the SD card, a USB drive or a PC.
- Send to Switch: a PC shares its games with the Switch over Wi-Fi or a USB cable. It only shares game files and folders.
- Every version keeps itself up to date, and only installs versions signed by the project.
- The home screen and the Windows app show what comes next first.

## 1.3.0, 2026-10-31

- NSZ, XCI and XCZ files can be compressed too.
- Windows app: Details closes the log when it's clicked again.

## 1.2.0, 2026-10-31

- Analyze says how much each game would save, before anything is compressed.
- The Windows app, and a home screen in a console window.

## 1.1.0, 2026-10-30

- Existing NSPs can be compressed, and a game and its update merged into one, or extracted to folders.

## 1.0.0, 2026-10-30

- Builds installable NSPs from folders, as hacBrewPack does, with the game data LZ4 compressed through the console's own compression layer.
