---
description: "What Touhou 14 throws at you: the kinds of attacks, and a guide to each stage with clips of the AI playing it."
---

# The game

Touhou 14, *Double Dealing Character*, is a "bullet hell" shooter: you fly around the bottom of the screen, shoot upwards, and thread your way through hundreds of bullets. It was made by ZUN, the one-person studio Team Shanghai Alice, and came out in 2013.

The AI plays **Reimu**, with her first weapon type, on **Lunatic**, the hardest of the four main difficulties.

## What matters for the AI

- **You're much smaller than you look.** Only a circle in the middle of Reimu, 2 pixels in radius, can be hit. The play area is 384 pixels wide and 448 tall, so squeezing between bullets is normal.
- **Two speeds.** She moves 4.5 pixels a frame, or 2 when moving slowly, which is for precise dodging. The game runs at 60 frames a second.
- **One hit costs a life.** There's no health bar.
- **Power.** Red items make your shots stronger, up to 4.00.
- **Bombs** clear the screen and get you out of trouble. The AI doesn't have a button for them, so it has to dodge everything.

## How a stage goes

There are six stages, and they nearly all have the same shape:

1. **Opening:** waves of small enemies.
2. **Midboss:** a short fight halfway through.
3. **Second stretch:** more enemies. We call this and the opening the **enemy sections**. In Stage 6 this one is almost empty.
4. **Boss:** a long fight in several parts.

Bosses switch between ordinary attacks and **spell cards**, which are named attacks with their own pattern and background. Each one ends when you've done enough damage or the timer runs out.

## The kinds of attacks

<div class="attack" markdown>
![Fans of blue bullets, one of them heading for the player, with rings of pink ones](../media/kind-aimed-1.jpg){ loading=lazy width=480 height=560 }
<div markdown>
### Aimed shots
Fired at where you are at that moment, like the small blue fan on the left here. The bigger one was aimed where the player had just been. A small move to one side is often enough, but moving too far each time runs you out of room.
</div>
</div>

<div class="attack" markdown>
![A tight spiral of blue bullets around the boss](../media/s1-boss-2.jpg){ loading=lazy width=480 height=560 }
<div markdown>
### Patterns
Rings, spirals and waves that have a set shape. The gaps are there, but you have to be in the right place when they reach you.
</div>
</div>

<div class="attack" markdown>
![Glowing purple bullets scattered across the whole screen](../media/s5-boss-2.jpg){ loading=lazy width=480 height=560 }
<div markdown>
### Scattered bullets
No clear shape, just bullets drifting everywhere. You have to find a new gap every moment.
</div>
</div>

<div class="attack" markdown>
![Long white lasers spreading out from the boss over a purple glow](../media/s2-boss-5.jpg){ loading=lazy width=480 height=560 }
<div markdown>
### Lasers
Long and solid, and in this game many of them bend. They cut the screen into pieces and can shut you in. Most common in Stages 2 and 4.
</div>
</div>

<div class="attack" markdown>
![Huge white bullets filling the right side of the screen](../media/s6-boss-4.jpg){ loading=lazy width=480 height=560 }
<div markdown>
### Big bullets
They take away most of the screen, so it's about finding the space that's left early enough.
</div>
</div>

<div class="attack" markdown>
![The boss at the bottom of an upside-down play area](../media/s5-boss-4.jpg){ loading=lazy width=480 height=560 }
<div markdown>
### Tricks
Some attacks change the rules. The Stage 5 boss turns the whole screen upside down. This doesn't bother the AI, which reads positions from the game's memory and never looks at the picture.
</div>
</div>

<div class="attack" markdown>
![The player, much bigger than normal, under a stream of white daggers](../media/s6-boss-8.jpg){ loading=lazy width=480 height=560 }
<div markdown>
### Making you bigger
One of the final boss's spell cards makes Reimu grow, and the spot that can be hit grows with her. The AI is told how big it is, and its warnings allow for it.
</div>
</div>

**Enemies themselves** are dangerous too. Touching one costs a life, and some appear near you or rush across the screen.

## Stage by stage

The last column is how many times the AI died there in 320 test playthroughs.

| | Midboss | Boss | Deaths |
|---|---|---|---|
| [Stage 1](stage-1.md) | Cirno | Wakasagihime | 1 |
| [Stage 2](stage-2.md) | Sekibanki | Sekibanki | 18 |
| [Stage 3](stage-3.md) | Kagerou Imaizumi | Kagerou Imaizumi | 11 |
| [Stage 4](stage-4.md) | Yatsuhashi Tsukumo | Benben Tsukumo | 51 |
| [Stage 5](stage-5.md) | Seija Kijin | Seija Kijin | 25 |
| [Stage 6](stage-6.md) | Seija Kijin | Shinmyoumaru Sukuna | 88 |

All the clips come from one playthrough in which the AI wasn't hit once.

### About the attack names

The Japanese names are what the game shows on Lunatic. For the English ones, we use the common fan or official translation where we could find it, and our own where we couldn't.
