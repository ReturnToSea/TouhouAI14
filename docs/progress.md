---
description: "Seven training runs, from random button presses to clearing the whole game, and what went wrong on the way."
hide:
  - navigation
---

# How it got better

Seven training runs, from random button presses to clearing the whole game. In each one, a network practised for hours and we changed something for the next. The first six only played Stage 1, to get the basics right before taking on everything.

An **update** is one round of learning: twelve copies of the game play for a few seconds, at high speed, and the network is adjusted a little based on what went well.

The **look-ahead** is a warning we give the network: for each move it could make, how long until that move gets it hit. Several of these training runs were about making it better.

## Stage 1: learning the basics

<div class="chart" markdown="0" data-chart="{&quot;kind&quot;: &quot;bars&quot;, &quot;title&quot;: &quot;Stage 1 playthroughs with no deaths, by training run&quot;, &quot;valueName&quot;: &quot;of 200 playthroughs&quot;, &quot;unit&quot;: &quot;%&quot;, &quot;yMax&quot;: 100, &quot;labelWidth&quot;: 72, &quot;columns&quot;: [&quot;Run&quot;, &quot;No deaths&quot;], &quot;points&quot;: [{&quot;label&quot;: &quot;Run 1&quot;, &quot;y&quot;: 0, &quot;note&quot;: &quot;At its end, 8,040 updates&quot;}, {&quot;label&quot;: &quot;Run 2&quot;, &quot;y&quot;: 85, &quot;note&quot;: &quot;At 3,000 of 3,031 updates&quot;}, {&quot;label&quot;: &quot;Run 3&quot;, &quot;y&quot;: 2, &quot;note&quot;: &quot;At 2,500 of 2,785 updates&quot;}, {&quot;label&quot;: &quot;Run 4&quot;, &quot;y&quot;: 94.5, &quot;note&quot;: &quot;At its end, update 20,925&quot;}, {&quot;label&quot;: &quot;Run 5&quot;, &quot;y&quot;: 92, &quot;note&quot;: &quot;At its end, update 19,289&quot;}, {&quot;label&quot;: &quot;Run 6&quot;, &quot;y&quot;: 98, &quot;note&quot;: &quot;At its end, 10,000 updates&quot;}, {&quot;label&quot;: &quot;Best now&quot;, &quot;y&quot;: 99, &quot;note&quot;: &quot;The whole-game network in the clips&quot;}]}"></div>

### Run 1: it learns

*December 16 · 8,040 updates · 3.8 hours · 152 days of game time*

The very first network started out dying within seconds. After 25 minutes it was already better at the opening than a simple hand-written dodging program, clearing it 92% of the time against 71%.

To practise efficiently, we split the stage into four parts and trained on each one separately. By the end, it cleared the opening and midboss at least 97% of the time, but it kept flying into enemies, because the look-ahead only covered bullets.

### Run 2: seeing enemies

*December 18 · 3,031 updates · 1.5 hours · 57 days of game time*

The look-ahead now covered enemies too, and used the game's exact rules for what counts as a hit. Deaths from touching an enemy nearly vanished: from about 30 in each of run 1's tests to 2, then none.

### Run 3: great at the parts, bad at the whole

*December 18 · 2,785 updates · 1.4 hours · 53 days of game time*

The look-ahead now followed bullets that speed up or turn, and the network cleared each part 97% of the time or more. Then, for the first time, we tested the whole stage in one go. Only **6%** of playthroughs had no deaths, and by the end of the training run it was 2%.

**What went wrong:** at the end of the opening, it had learned to fly to the top of the screen, right where the midboss appears. In practice the opening ended there, so it never found out that was a bad idea.

**It wasn't just this run.** When we went back and tested the older networks the same way, run 1 had the same kind of problem. It cleared the boss 95% of the time in practice, but died there about once in every full playthrough. Runs 1 and 3 both got worse at the full stage as they trained for longer. Run 2 did well at it, at 85%, and we don't know if that was luck.

### Run 4: practising the whole stage

*December 18-19 · 18,424 updates · 10.4 hours · 349 days of game time*

This carried on from run 3, with three of the twelve copies playing the stage from start to finish. After only 500 more updates, playthroughs with no deaths jumped to about **90%**. It then levelled off at around 93%, however long it trained.

### Run 5: fixes that didn't help

*December 19 · 4,930 updates · 2.8 hours · 94 days of game time*

A code review found real mistakes in training, but fixing them made no clear difference: still around 93%. What it did show was that the network never settled. Its results went up and down from one hour to the next, and our best guess was that it kept learning at full speed and undoing its own progress.

### Run 6: letting it settle

*December 19-20 · 10,000 updates · 7.4 hours · 190 days of game time*

A fresh start with two changes: learning slowed down gradually to a stop, and the look-ahead became exact for nearly every bullet, enemy and laser in the game. It finished with **98%** of playthroughs having no deaths. Because we changed both at once, we can't say how much each one helped.

## The whole game

*December 21-22 · 30,000 updates · 29.3 hours · 520 days of game time*

A new network, trained from scratch on all six stages. The game is split into 27 parts: nine copies practise one part at a time, and three start at Stage 1 and play until they get hit.

<div class="chart" markdown="0" data-chart="{&quot;kind&quot;: &quot;line&quot;, &quot;title&quot;: &quot;Deaths per playthrough, as training went on&quot;, &quot;valueName&quot;: &quot;deaths a playthrough&quot;, &quot;xLabel&quot;: &quot;Updates&quot;, &quot;xMax&quot;: 30000, &quot;xTicks&quot;: [0, 5000, 10000, 15000, 20000, 25000, 30000], &quot;yMax&quot;: 14, &quot;yTicks&quot;: [0, 2, 4, 6, 8, 10, 12, 14], &quot;columns&quot;: [&quot;After updates&quot;, &quot;Deaths per playthrough&quot;], &quot;reference&quot;: {&quot;y&quot;: 0.61, &quot;label&quot;: &quot;Ten networks averaged&quot;}, &quot;points&quot;: [{&quot;x&quot;: 554, &quot;y&quot;: 13.1, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 1162, &quot;y&quot;: 10.85, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 2242, &quot;y&quot;: 5.6, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 3424, &quot;y&quot;: 3.62, &quot;note&quot;: &quot;7.5% had no deaths&quot;}, {&quot;x&quot;: 5123, &quot;y&quot;: 6.38, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 6499, &quot;y&quot;: 4.9, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 7044, &quot;y&quot;: 5.33, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 7562, &quot;y&quot;: 6.55, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 8311, &quot;y&quot;: 11.07, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 9022, &quot;y&quot;: 9.4, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 9923, &quot;y&quot;: 11.03, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 10558, &quot;y&quot;: 10.03, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 11655, &quot;y&quot;: 3.08, &quot;note&quot;: &quot;2.5% had no deaths&quot;}, {&quot;x&quot;: 12391, &quot;y&quot;: 4.83, &quot;note&quot;: &quot;0% had no deaths&quot;}, {&quot;x&quot;: 13084, &quot;y&quot;: 1.57, &quot;note&quot;: &quot;10% had no deaths&quot;}, {&quot;x&quot;: 14050, &quot;y&quot;: 1.57, &quot;note&quot;: &quot;20% had no deaths&quot;}, {&quot;x&quot;: 15337, &quot;y&quot;: 1.45, &quot;note&quot;: &quot;20% had no deaths&quot;}, {&quot;x&quot;: 16128, &quot;y&quot;: 2.5, &quot;note&quot;: &quot;5% had no deaths&quot;}, {&quot;x&quot;: 17477, &quot;y&quot;: 2.38, &quot;note&quot;: &quot;5% had no deaths&quot;}, {&quot;x&quot;: 18034, &quot;y&quot;: 1.02, &quot;note&quot;: &quot;37.5% had no deaths&quot;}, {&quot;x&quot;: 19268, &quot;y&quot;: 1.3, &quot;note&quot;: &quot;25% had no deaths&quot;}, {&quot;x&quot;: 20020, &quot;y&quot;: 1.85, &quot;note&quot;: &quot;7.5% had no deaths&quot;}, {&quot;x&quot;: 22072, &quot;y&quot;: 2.48, &quot;note&quot;: &quot;5% had no deaths&quot;}, {&quot;x&quot;: 23691, &quot;y&quot;: 1.38, &quot;note&quot;: &quot;20% had no deaths&quot;}, {&quot;x&quot;: 25683, &quot;y&quot;: 1.1, &quot;note&quot;: &quot;30% had no deaths&quot;}, {&quot;x&quot;: 27706, &quot;y&quot;: 0.95, &quot;note&quot;: &quot;37.5% had no deaths&quot;}, {&quot;x&quot;: 29754, &quot;y&quot;: 0.78, &quot;note&quot;: &quot;47.5% had no deaths&quot;}]}"></div>

### Good fast, then much worse

It learned the basics surprisingly quickly. After 3,400 updates it was down to 3.6 deaths a playthrough, and a few had none at all.

Then it went backwards. By 10,000 updates it was dying about ten times a playthrough, as if it had forgotten how to play.

**What probably went wrong:** the rule for choosing what to practise had a gap in it, and some hard parts stopped getting a turn. One was the middle of the final boss fight, which got no practice at all for about 6,500 updates. By the end of that, it was causing six deaths a playthrough by itself.

When that part came back into practice, deaths fell quickly. We then changed the rule so that no part waits much more than 600 updates, and parts it dies in more often get more turns. By 13,000 updates it was down to 1.6 deaths a playthrough.

**There's a second suspect.** The three copies that play from the start kept crashing, and they were missing from about update 600 to 10,000. They came back shortly before it recovered, so that may have helped too.

### Good one hour, worse the next

After that it was good overall but jumpy. It would get better at one part and slip at another, so a network could be clearly worse than one saved an hour or two earlier. It got steadier near the end, as learning slowed down.

### The trick that worked best: averaging

Every saved network is just a long list of numbers. We took ten of them, saved over nearly five hours of training, and averaged the numbers into one network. Each one's weak spots seem to mostly cancel out.

At **0.61 deaths a playthrough**, the average scored better than every single saved network we've tested, though the closest one, from near the end of training, is too close to call. It's the one in the clips, and it took no extra training.

It doesn't always work. This was the best of nine averages we tried, and averaging the last ten networks was no better than just using the final one. So we picked it by testing, then checked it on new playthroughs, where it did just as well.

??? info "Details: how these numbers were measured"
    **Both graphs** come from tests done again on December 22, so that every network faced the same thing: the same version of the game tool, the same eight sets of random numbers, and always playing the network's top choice. Each bar is 200 playthroughs of Stage 1 and each point is 40 playthroughs of the whole game. With 40 runs, small differences between neighbouring points can be chance.

    **The older networks got a better look-ahead here than they had at the time,** because the tool has improved since. That can make them look better or worse than they did then. At update 2,242, for example, the original test gave 10.4 deaths a playthrough, and this one gives 5.6. Run 1 was never tested on the full stage at the time, so its result comes only from these tests. For Stage 1 the old and new results agree closely where we have both: 6% and 6.5% for run 3 at update 1,500, 88% and 91% for run 4 at update 3,000, and 98% both times for run 6.

    **The 0.61** is from 320 playthroughs on other sets of random numbers. On the 200 that weren't used to choose the network, it was 0.59.

    | | Updates | Training time | Decisions | Game time | Inputs |
    |---|---|---|---|---|---|
    | Run 1 | 1 to 8,040 | 3.8 h | 395 million | 152 days | 589 |
    | Run 2 | 1 to 3,031 | 1.5 h | 149 million | 57 days | 623 |
    | Run 3 | 1 to 2,785 | 1.4 h | 137 million | 53 days | 623 |
    | Run 4 | 2,502 to 20,925 | 10.4 h | 906 million | 349 days | 623 |
    | Run 5 | 14,502 to 19,289 | 2.8 h | 242 million | 94 days | 623 |
    | Run 6 | 1 to 10,000 | 7.4 h | 492 million | 190 days | 623 |
    | Whole game | 1 to 30,000 | 29.3 h | 1,348 million | 520 days | 693, later 949 and 950 |

    Training time leaves out pauses of more than 5 minutes. The network makes a decision every 2 frames, and game time is how long that much play would take at normal speed. Every network has two hidden layers of 128 units. Run 4 started from run 3's update 2,500 and run 5 from run 4's update 14,500, and run 5 was restarted once at 16,500.
