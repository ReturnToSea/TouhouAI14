---
description: "An AI that clears Touhou 14 on Lunatic, on one credit and without bombs. It learned by playing the real game."
hide:
  - navigation
  - toc
---

# An AI that beats Touhou 14 on Lunatic

Touhou 14 is a "bullet hell" game: you fly a small character around the screen and dodge hundreds of bullets at once. One hit costs a life.

This AI plays the real game on **Lunatic**, the hardest of its four main difficulties. It wins on **one credit**, which means never continuing after a game over. And it never uses a **bomb**, the button that clears the screen when you're in trouble. Nobody showed it how to play. It started with random button presses and learned from what happened.

<figure class="clip" markdown="0">
<video src="media/s6-boss.mp4" poster="media/s6-boss.jpg" muted loop playsinline preload="none" aria-label="The AI fights the final boss, Shinmyoumaru Sukuna, from start to finish"></video>
</figure>

*The whole final boss fight, from a playthrough where the AI never got hit. It's the small figure in red and white, and the fight starts after a short talk. The hearts on the right are spare lives it picked up on the way.*

<div class="numbers" markdown="0">
<div><span>of playthroughs would clear the game on one credit</span><strong>100%</strong></div>
<div><span>finish without a single death</span><strong>56%</strong></div>
<div><span>deaths in an average playthrough</span><strong>0.61</strong></div>
<div><span>bombs used</span><strong>0</strong></div>
</div>

These come from 320 full test playthroughs. In a test, the AI's lives are topped back up if they run low, so that we always get to see the whole game. It hardly needs it: that happened in 4 of the 320, and all of them would have been clears without it.

## How it was done

Touhou 14 was never made to be played by a program, so the first job was a tool that sits inside the running game. It reads where every bullet, enemy and laser is, presses the buttons, and runs the game many times faster than normal. It also tells the AI how long each move would stay safe, but the AI decides what to do.

Twelve copies of the game then ran side by side while a small neural network practised. It earned points for damaging enemies and staying alive, and lost a lot for getting hit. The final network trained for about 29 hours, and in that time it played as much Touhou as you'd get through in 520 days without sleeping. Six earlier attempts, on Stage 1 only, took another 27 hours.

## Look around

- [**The game**](the-game/index.md): what Touhou 14 throws at you, with a guide to each stage and clips of the AI playing it.
- [**How it works**](how-it-works.md): what the AI sees, how it chooses and how it learns.
- [**How it got better**](progress.md): every training run, what changed and what it did to the results.
- [**Where it is now**](now.md): how good it is, where it still dies and what it can't do.
- [**What's next**](next.md): ideas for dying less and scoring more.
- [**Technical notes**](notes/plan.md): the design, the reverse engineering and a [log](log/index.md) of all the work.
