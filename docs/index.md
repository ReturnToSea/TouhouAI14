---
hide:
  - navigation
  - toc
---

# An AI that beats Touhou 14 on Lunatic

It plays the real game, on the hardest main difficulty, on one credit and without using a single bomb. It learned everything by playing, starting from random button presses.

<figure class="clip" markdown="0">
<video src="media/s6-boss.mp4" poster="media/s6-boss.jpg" muted loop playsinline preload="none" aria-label="The AI fights the final boss, Shinmyoumaru Sukuna, from start to finish"></video>
</figure>

*The whole final boss fight, from a run where it never got hit.*

<div class="numbers" markdown="0">
<div><span>of runs beat the final boss</span><strong>100%</strong></div>
<div><span>of runs finish without a single death</span><strong>56%</strong></div>
<div><span>deaths in an average run</span><strong>0.61</strong></div>
<div><span>bombs used</span><strong>0</strong></div>
</div>

These come from 320 full test runs of the best network. In a test, its lives are topped back up after a death so we can see the whole game, but that rarely matters: 97% of runs had two deaths or fewer, and you start the game with two spare lives.

## How it was done

Touhou 14 was never made to be played by a program, so the first job was a tool that sits inside the running game. It reads where every bullet, enemy and laser is, presses the buttons, and runs the game many times faster than normal.

Twelve copies of the game then ran side by side while a small neural network practised. It scored points for damaging enemies and staying alive, and lost a lot for getting hit. In about 57 hours of training it played the equivalent of nearly four years of Touhou.

## Look around

- [**Where it is now**](now.md): how good it is, where it still dies and what it can't do.
- [**How it got better**](progress.md): every training run, what changed and what it did to the results.
- [**What's next**](next.md): ideas for dying less and scoring more.
- [**How it works**](how-it-works.md): what it sees, how it chooses and how it learns.
- [**The game**](the-game/index.md): what Touhou 14 throws at you, with a guide to each stage and clips of the AI playing it.
- [**Technical notes**](notes/plan.md): the design, the reverse engineering and a [log](log/index.md) of all the work.
