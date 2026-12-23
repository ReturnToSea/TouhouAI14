---
hide:
  - navigation
---

# What's next

Nothing here is being worked on right now. It's the list for when the project picks up again.

**Planned** means we know what to do. **Idea** means it might help, but nobody has tested it. **Tested** means we tried it and know the answer.

## Die less

### Start practice where real play does
**Planned, and first in line.** To practise a part of the game, training first has to get there, and it does that with an untrained network that can't be hurt. It takes longer and ends up in different places than a real run. In the second half of Stages 1 to 5, practice always starts later than real runs do.

Using the trained network for the lead-up would fix that. We expect it to directly help with roughly 7 to 14 of the first 176 deaths we studied, and to stop some bad habits from forming.

### Keep training, with less randomness
**Planned.** During training the network rolls dice between its choices, which is how it finds new ideas. When tested, it always takes its favourite. With the dice, it dies about three times as often, so it spends much of its practice in trouble it wouldn't normally get into.

The plan is to carry on from the best network with sharper choices, for about 15 hours.

### Make death cost more in enemy sections
**Idea.** Getting hit costs 34 points between bosses, but 200 against one. That may be why it flies so close to enemies in the Stage 6 opening.

### Warn it about enemies that are about to appear
**Idea.** In the Stage 6 opening, enemies appear at exactly the same times in every run, close to where the player is. The network knows roughly how far into the stage it is, but not precisely enough to be ready.

### A bigger network
**Idea.** It's very small by today's standards. We haven't found proof that its size is holding it back, though, and a bigger one would run and learn more slowly.

### A smarter look-ahead
**Tested, and not worth it for now.** Today's look-ahead only checks what happens if you keep going the same way. We tried one that can change direction, on recordings of 194 deaths.

It did find a few more ways out, but it didn't spot trouble any earlier, and it was far too slow. Most of the time the network already had a useful warning and didn't act on it, so better practice should help more.

## Score more

Once it hardly ever dies, the next goal is the highest score it can get, without dying more often.

### Pick up items
**Idea.** Items are worth a lot of points, but the network ignores them once its power is full. The tricky part is rewarding them without teaching it to take silly risks.

### Graze more
**Idea.** The game gives points for letting bullets pass very close by. Making a boss fight last longer to do more of that is fine, if the final score ends up higher.

### Keep track of the score
**Idea.** Our tests don't record the final score yet, and that has to come first. Score might also be better handled by a separate network, so the good survival one is never at risk.

## Bigger ideas

### Other characters and difficulties
**Idea.** Everything so far is for one character on one difficulty. The tool would work for others, but each would need its own training.
