# Credits

**Torchlight** was made by Runic Games. This project exists because the game is still a joy to play. Buy it.

None of the following is included in this repository.

## Used to build or run

| Project | Used for | Licence |
|---|---|---|
| [Ghidra](https://github.com/NationalSecurityAgency/ghidra) (National Security Agency) | Reading the original program | Apache 2.0 |
| [LLVM and clang](https://llvm.org) | Disassembly and compiling | Apache 2.0 with LLVM exceptions |
| [SDL 2](https://www.libsdl.org) | Window, input and sound on Linux; loaded when the game starts | zlib |
| [zlib](https://zlib.net) | Unpacking the game's data | zlib |
| [Mesa](https://www.mesa3d.org) | OpenGL and Vulkan drivers on Linux | MIT, mostly |
| [DepotDownloader](https://github.com/SteamRE/DepotDownloader) | Downloading the Mac version | GPL 2.0 |

## Inside the game

Torchlight's Mac version comes with these libraries. The tools translate the copies in your own download. Their authors'
licences and copyright notices still apply to them.

| Project | Licence |
|---|---|
| [OGRE](https://www.ogre3d.org) 1.6.5, with its OpenGL, particle and octree plugins | LGPL 2.1 (OGRE changed to MIT from 1.7) |
| [CEGUI](http://cegui.org.uk) | MIT |
| [SILLY](http://cegui.org.uk) | MIT |
| [FreeType](https://freetype.org) | FreeType License or GPL 2 |
| [FreeImage](https://freeimage.sourceforge.io) 3.13.1 | FreeImage Public License or GPL |
| [PCRE](https://www.pcre.org) | BSD |
| [Expat](https://libexpat.github.io) | MIT |
| [TinyXML](https://sourceforge.net/projects/tinyxml/) | zlib |
| zziplib | LGPL 2 / MPL 1.1 |

`src/bridge/fast.c`, `scene.c` and `skin.c` hold new versions of some small OGRE functions, and `load.c` of two zziplib
functions and one of the game's own. `gear.c` has two of the game's own. They were written for this project after studying what the originals do.
Because OGRE 1.6 and zziplib are under the LGPL, `fast.c`, `scene.c`, `skin.c` and `load.c` are too: version 2.1 or later,
in [LICENSE.LGPL](LICENSE.LGPL). Everything else in this repository is under the MIT licence.

The game also uses FMOD Ex, by Firelight Technologies, and Steamworks, by Valve. Neither is used here: `fmod.c`
and `steam_fmod.c` are this project's own stand-ins. `vorbis.c` was written from the Vorbis I specification published
by the [Xiph.Org Foundation](https://xiph.org/vorbis/).
