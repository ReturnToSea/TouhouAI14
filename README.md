# TouhouAI14

An AI that beats Touhou 14 (*Double Dealing Character*) on Lunatic, on one credit and without bombs. It learned by playing the real game.

**Read about it, with clips, at https://returntosea.github.io/TouhouAI14/**

In 320 full test playthroughs, every one would have cleared the game on one credit, and 56% had no deaths at all.

## What's in here

| Folder | What it is |
|---|---|
| `native/` | The tool that runs inside the game (C): reads memory, presses keys, runs the network, saves and restores the game |
| `tools/train/` | Training, testing and watching the network (Python, PyTorch) |
| `tools/pc/` | Starting the game and long jobs, and checking that nothing changes how the game plays |
| `docs/` | The site, including the [design](docs/notes/design.md) and a [log](docs/log/index.md) of the work |

You need your own copy of the game (version 1.00b). No game files or trained networks are included.

This is an unofficial, non-commercial fan work, not connected with Team Shanghai Alice. Touhou Project, its characters, images and music belong to them.
