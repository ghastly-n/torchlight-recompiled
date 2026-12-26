# Regenerating the recompiled code from your own copy of the game

The recompiled game code is not in this repository, because it is derived from Runic Games' program
files. These tools produce it from your own Steam copy of Torchlight. They decompile the game's
program files and translate them to C, which `build.sh` then compiles for your computer.

## What you need

| Tool | Linux | Mac |
|---|---|---|
| The Steam Mac version of Torchlight (app 41500) | See the main README | The same, or from Steam: right-click Torchlight → Manage → Browse local files |
| Ghidra 12.2 | [Download](https://github.com/NationalSecurityAgency/ghidra/releases) and unpack it in the top folder of this repository | The same |
| A Java 25 JDK, for Ghidra | `sudo apt install openjdk-25-jdk-headless` | `brew install --cask temurin` |
| Python 3 and LLVM's `objdump` | `sudo apt install python3 llvm` | `xcode-select --install` |

You also need about 3 GB of free disk space for this step and 8 GB of memory. Other versions of Ghidra may find functions
differently; 12.2 is the one that was tested.

**Linux on ARM:** Ghidra comes without its native programs (the decompiler and the demangler) for this system. That's
fine: these tools never use them. Java does the rest.

## Run it

From the top folder of this repository:

```
tools/regenerate.sh game/TorchlightMac.app
./build.sh
```

`regenerate.sh` finds Ghidra in this folder, the one above it, your home folder or the one in `GHIDRA_HOME`, and Java
in the usual places or `JAVA_HOME`.

It took 22 minutes on a 2-core test machine, most of it in Ghidra. Each step keeps its results in `regen_work/`. If you stop the run, starting it again carries on from where it
stopped. When it has finished you can delete `regen_work/`. Running it again rewrites only the
files whose contents change, so the next `./build.sh` only recompiles those.

It writes:

| Output | What it is |
|---|---|
| `src/units/<Module>/` | The recompiled C code: one folder for each of the 16 program files, one file for each 64 KB of original code |
| `src/weak/` | Marks the recompiled functions that the bridge replaces with its own versions. The original is dropped, or kept as `orig_f_<address>` when the bridge refers to it by that name |
| `src/bridge/dispatch.c` | Table that maps original addresses to recompiled functions |
| `src/bridge/imports_linked.c` | Imports, stubs, pointer fix-ups and static initialisers, as dyld would set them up |
| `src/bridge/eh_tables.c` | C++ exception unwind table |
| `src/bridge/entry.h` | The game's entry point, and whether the files are the unchanged full version (otherwise it runs as the demo) |
| `image.bin` | The game's memory layout and data, loaded at startup |

The tools check every program file against the SHA-256 of the build the bridge was written for (see
`tl/modules.py`). If your copy differs, they stop. `--any-build` makes them carry on anyway, but the
bridge's hand-written replacements of specific functions (`fast.c`, `scene.c`, `skin.c`, `load.c`, `gear.c`, `cursor.c` and others) use fixed
addresses, so a different build needs those updated.

`build.sh` then runs `src/gen_stubs.py`, which writes `src/bridge/stubs.h`: where each fixed call leads, so that it
becomes a direct call.

## How it works

1. **Extract.** Copies the game executable, Ogre, CEGUI and their plugins out of the app (16 Mach-O
   files) and keeps their 32-bit Intel parts.
2. **Switch tables** (`tl/discover.py`). Compilers turn `switch` statements into jumps through a table. Finding out where
   those can go is what Ghidra normally needs its decompiler for. These tools read the tables from the program files
   themselves, in the five shapes the compiler used, and `TLSwitches.java` hands them to Ghidra before its analysis.
   Compared with what the decompiler finds, this covers all of its 601 tables and 124 more.
3. **Analyse.** Ghidra analyses each file at the address it will occupy at run time, creates
   functions in any stretch of code its analysis missed (`TLFillGaps.java`), and exports every
   function's P-code (`TLExportPcode.java`). P-code is Ghidra's processor-neutral description of
   each instruction.
4. **Link** (`tl/macho.py`). Lays the 16 files out like the macOS loader would: rebasing, binding
   imports between them, and listing what the bridge must provide.
5. **Discover** (`tl/discover.py`). Looks for code that is reachable but not yet a function entry:
   - targets of calls, branches and fall-through
   - pointers the loader binds or slides into code (vtables, function tables)
   - every symbol defined in a code section
   - static initialisers and exported symbols
   - the cases of the switch tables
   - callbacks the executable passes as constants

   Ghidra creates and exports those functions in rounds until nothing new turns up. Each round
   starts from the saved analysis, so new functions do not cut neighbouring ones short. Functions
   that catch C++ exceptions are exported again together with their landing pads
   (`TLExportEH.java`). A function whose export still runs off its end is exported again on its own.
   Where the unwind table gives its extent, that export follows its raw control flow over the
   range. Where a function has several exports, the exception-aware one wins, then the most
   complete.
6. **Translate** (`tl/pcode2c2.py`, with `tl/pcode2c.py` as the fallback). Turns each function's
   P-code into a C function. The emulated 32-bit memory lives in `MEM` and the registers in `CPU`.
7. **Tables.** Writes the dispatch, import and unwind tables, the entry point and `image.bin`.

| File | Role |
|---|---|
| `regenerate.sh` | Finds the tools and starts `regen.py` |
| `regen.py` | Runs the steps above; `--help` lists its options |
| `ghidra_scripts/*.java` | Ghidra scripts run in headless mode |
| `check_public.sh` | Checks that nothing from the game is about to be published |
| `tl/modules.py` | The 16 program files: their paths in the app, load addresses and checksums |
| `tl/macho.py` | Mach-O reader and loader |
| `tl/eh_parse.py` | `__eh_frame` / LSDA reader |
| `tl/pcodeidx.py` | Indexes the P-code exports |
| `tl/discover.py` | Finds missing function entries |
| `tl/translate.py`, `tl/pcode2c*.py`, `tl/unit_rt.h` | P-code to C |

## Checking a change to the tools

The translated code should come out the same after a change that isn't meant to alter it. Keep a copy of `src/units` and
compare. `image.bin`, `imports_linked.c` and `eh_tables.c` depend only on the game files and should never change.
