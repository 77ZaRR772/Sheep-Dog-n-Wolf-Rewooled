<p align="center">
    <img src="https://github.com/SDW-Community/Sheep-Dog-n-Wolf-Rewooled/blob/main/res/banner.png?raw=true" style="width: 512px;" />
</p>

<h1 align="center">Sheep, Dog 'n' Wolf: Rewooled</h1>

<h3 align="center">An open-source multiplatform implementation of Sheep, Dog 'n' Wolf PC </h3>


<div align="center">


[![github.com](https://img.shields.io/github/v/release/SDW-Community/Sheep-Dog-n-Wolf-Rewooled.svg?color=green)](https://github.com/SheepStealer2001/Sheep-Dog-n-Wolf-Rewooled/releases/latest)

</div>

---
### Introduction
Sheep, Dog 'n' Wolf: Rewooled is an open-source, multiplatform reimplementation of the Sheep, Dog 'n' Wolf game (also known as Sheep Raider) with modern systems support and several bug-fixes and enhancements.

### Setup Instructions

1. Obtain the PC version game files (game disc image in CUE/BIN/ISO format or installed game folder). **You need to provide your own game files, this project does not include any of the game's assets.**

   **Note:** Support for the Playstation version's files is highly experimental and therefore using it would be for testing purposes only.

2. Download the [latest version of Sheep, Dog 'n' Wolf: Rewooled](https://github.com/SheepStealer2001/Sheep-Dog-n-Wolf-Rewooled/releases/latest)
3. Extract the ZIP file from the previous step into its own folder.
4. You have 2 ways of using Rewooled:

   * Using the launcher **(recommended)** - This uses a dedicated launcher to play the game without modifying your game installation and has the most configuration options accessible
   * Using the Rewooled game EXE - This replaces the game's EXE so you can run Rewooled as though it was the original game but offers less configuration options and modifies your game installation
5. If using the launcher:

   * Run `SheepLauncher.exe`. If running it for the first time, follow the steps to set up the launcher. In case you accidentally skipped the first-time setup or wish to change the settings, the manual configuration steps follow.
   * Click on "Installation Settings" and click on "Folder" if you have an installed game folder or "Disc Image" if you have the game in a disc image (CUE/BIN/ISO format)
   * Browse to your game's data and click on "Select Folder" if you have an installed game folder or "Open" if you have the game in a disc image
   * Once selected, click on "Close" to close the "Installation Settings" screen
   * (Optional) Click on "Video Settings" to check and set your preferred resolution and renderer
   * Click on "Play" to play the game.

6. If using the Rewooled game EXE:

   * **This method only works on the PC version and if you have installed it/have an installed game folder.**

      **Note:** If you have a disc image version of the game, mount the image and install it. The game installation folder can then be used for the next steps. The disc image can be unmounted after installation.

   * Make a backup of `SheepD3D.exe` in the game's installation folder.
   * Copy `SheepD3D.exe` from the Rewooled folder in step 3 into the game installation folder. Overwrite the `SheepD3D.exe` present there.
   * Play the game normally

7. The game is playable with all the features listed below. Most of the Rewooled-specific settings are accessible in-game from the "Options" menu under the "Rewooled Settings" sub-menu. Some (such as selecting the renderer and skipping to a specific level when starting the game) can only be changed via the launcher.

### Features

* **Multiplatform 64-bit Application:** All Windows-only APIs were replaced with SDL3, allowing the game to work on other platforms and run in native 64-bit
* **Multiple Modern Renderers:** Support for Vulkan, DX12 and Metal, replacing the legacy DirectX 7 renderer of the original game
* **Modern Controller Support:** Support for modern controllers via SDL3
* **Scaled Textures Support:** Support for swapping texture for arbitrarily sized PNGs
* **Unlocked Framerate:** The game runs at high framerates without bugs
* **Language Packs:** Export a language pack from your copy of the game, or drop new language packs into your "Languages" folder to use them in-game. Menu options let you switch both text and voice languages in-game.
* **Extended In-Game Graphics Options:** All of these apply in real time, with no restart needed:
   **Texture Filtering:** Toggle between bilinear and nearest neighbor,
   **Screen Percentage:** adjustable from 25% to 200%.
   **MSAA:** Anti-aliasing up to 8x.
* **Original Game Bug-fixes and enhancements:** Original game bugs were fixed such as issues when running above 30 FPS, bugs making the infamous level 10 boss excessively difficult (the boss was also lightly enhanced to make the fight more fair), PC brightness color issues
* **Saves moved to files instead of Windows registry:** The original PC game used the Windows registry to store savegames, Rewooled moves them to `%APPDATA%\Infogrames\Sheep, Dog'n Wolf DX7` on Windows for ease of backup
* **Level Skip:** The Rewooled launcher offers an advanced option to skip to specific levels for speedrunners and experienced players.

### Known Issues

Rewooled is under active development and while the game is stable and fully completable, there are some known issues:

* The credits video playing after the ending in-game cut-scene currently does not play due to the incompatibility of the video codec on modern Windows systems. The credits video can be viewed [here (PS1 version longplay)](https://youtu.be/zzIHgx7o3xk?si=mJmqCSH6ub6nN3SM&t=12506) until a fix for this issue is found.
* If your game installation has custom input overrides (e.g. Xidi's dinput8.dll), it prevents Rewooled's controller implementation from working. Therefore, remove any custom modifications to your game installation before using Rewooled.
* PSX version game file support is highly experimental and there are bugs
* Original PC game saves work but need to be manually copied from Windows registry:
   1. Open the SdwSaves key under "Computer\HKEY_CURRENT_USER\SOFTWARE\Classes\VirtualStore\MACHINE\SOFTWARE\WOW6432Node\Infogrames\Sheep, Dog'n Wolf DX7\Progress"
   2. Export the key to a .REG file
   3. Open the exported .reg file in a text editor like Notepad++
   4. Copy the values after "SdwSaves"=hex: and until the next new line
   5. Paste it into a new text file/tab and find and replace all the ", " and new line together with a single space (simply highlighting them in Notepad++ and doing a find & replace is enough)
   6. Replace all , with a single space
   7. If you already have Rewooled saves, make a backup copy of then open "%APPDATA%\Infogrames\Sheep, Dog'n Wolf DX7\Progress.dat" with a hex editor like HxD
   8. Copy the block of hex values left at step 6 into the file starting at the third line (starting with SC..) until the end of the file.
   9. Save the edited file and play Rewooled normally.

### Nintendo Switch Version

A project based on Rewooled has ported the game to Nintendo Switch.

You can check it out [here](https://github.com/adumah/SheepDogWolf-NX)

**Disclaimer: The Switch port project is not affiliated with the Rewooled project.**

### For Mac Users

As the releases are unsigned, to prevent your OS from blocking the execution, you will need to run:

`xattr -r -d com.apple.quarantine Rewooled.app`

### Building

Rewooled officially builds for **Windows (MSVC, x64)**, **macOS (Apple Clang, arm64)** and **Linux (Clang, x86_64 or arm64)**.

For Linux users, it is also possible to cross-compile for Windows 64-bit using MinGW-w64 (Clang) via the provided `build_win64.sh` script. This requires the `mingw-w64-gcc` package (on Arch Linux). Note that the resulting `.exe` requires the MinGW runtime DLLs (e.g., `libstdc++-6.dll`, `libgcc_s_seh-1.dll`, `libwinpthread-1.dll`) to be present in the game folder to run.

You need your own copy of the game: its data is read at run time and is not part of this repository.

### How Rewooled Was Made

The decompilation was done with Claude and Codex coordinating via an MCP mailbox server - reading the machine code, naming, writing the source. In-game testing and technical knowledge about the game's inner workings came from the Sheep Raider community.

## Credits
* **lu9** For making an icon for this project
* **uhwot**, for [sdw_re_stuff](https://github.com/uhwot/sdw_re_stuff) (MIT): the research into the game's asset formats (WAR, DAV, SND and others), with an exporter and ImHex patterns.
* **The whole Sheep Raider Discord community**, for helping crack this game open.

## License

Rewooled is provided under the MIT License (see LICENSE for details).
