---
hide:
  - navigation
---

# How it works

There are three parts: a tool that runs and reads the game, a small neural network that decides what to press, and a training program that makes the network better.

## Playing

```mermaid
flowchart LR
    A[Touhou 14] -->|where everything is| B[What it sees<br>950 numbers]
    B --> C[Neural network]
    C -->|which way to move| A
```

Thirty times a second, the tool reads the game's memory and turns it into a list of 950 numbers. The network turns those into a choice, and the tool presses the keys. It all runs inside the game, so there's no delay and no screen reading.

## What it sees

The network never sees the picture. It gets facts, all measured from where Reimu is:

- **Bullets:** where the 64 most threatening ones are, how fast they're moving and how big they are, plus a rough count of all the others.
- **Enemies, bosses and lasers:** where they are and which way they're moving.
- **Progress:** the stage, the part of the stage, the boss's attack and the time left on it.
- **Itself:** where it is, its power, and how big the spot that can be hit is.
- **The look-ahead:** for each possible move, how long it could keep going that way before something hits it, up to half a second.

**The look-ahead matters most.** It copies the game's own rules for how bullets, enemies and lasers move, so it's nearly always right about what's already on the screen. It can't know about bullets that haven't been fired yet.

It only gives information. Nothing stops the network from choosing a move that's about to get it hit, because we wanted it to learn to survive by itself.

## What it can do

It has 18 choices: stay still or go in one of eight directions, each at normal or slow speed. It's always shooting. There's no choice for using a bomb.

## How it learns

At first, its choices are random. During training it gets points:

| What happens | Points |
|---|---|
| Damaging enemies and bosses | The main way to earn points |
| Beating a boss's attack | A bonus, bigger if it was quick |
| Staying alive in an enemy section | A little each moment |
| Picking up power | A little, until it's full |
| Getting hit | -34 in enemy sections, -200 against a midboss or boss |

After every second or two of play, the training program works out which choices led to more points than expected and makes them a bit more likely. Do that tens of thousands of times and it learns to play. The method is called **PPO**, and it's widely used for training AI to play games.

## Practising quickly

- **Twelve copies of the game** run at once without drawing anything, together about 400 times faster than normal play.
- **Practice starts anywhere.** The tool can save the game at any moment and jump back to it in a few thousandths of a second, so the network doesn't have to play five stages to practise the sixth.
- **Hard parts get more practice.** The game is split into 27 parts, and the ones it dies in most come up more often.
- **Three copies always play from the start,** because being good at each part isn't the same as being good at the whole game. We [learned that the hard way](progress.md#run-3-great-at-the-parts-bad-at-the-whole).

## Testing

A network is tested by playing full runs with no training going on, always picking its top choice. If it dies, its lives are topped back up and it carries on, so we can count every death in the whole game.

??? info "Details: the network and the training settings"
    - **Network:** two separate networks of the same shape, one choosing the move and one judging how well things are going. Each has 950 inputs and two layers of 128 units with tanh. The one that chooses has about 140,000 numbers in it, which is tiny by today's standards.
    - **Decisions:** one every 2 frames, made on the processor inside each game copy. Only the learning happens on the graphics card.
    - **PPO settings:** discount 0.995, GAE 0.95, clip 0.2, 4 passes in batches of 8,192, entropy bonus 0.01, learning rate falling from 0.0003 to 0 over the run, 49,152 decisions an update.
    - **Points:** damage / 100, 0.01 per frame survived in enemy sections, 0.02 per unit of power.
    - **More:** the [design notes](notes/design.md), the [hook](notes/hook.md) and the [checks on the look-ahead](notes/audit.md).
