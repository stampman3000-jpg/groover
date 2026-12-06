# Groove library

Groove's factory list is one ordered list, grouped by category: swing, shuffle, jazz, hip hop, African, funk, then other. Empty steps stay at 0 ticks and 100% velocity, so a note on an empty step does not move. Amount still scales the timing. 100% is the pocket below. The original Swing 62% is unchanged, and it is the one checked on an MPC One at 110% amount.

A groove file can carry `category`, `source`, and `credit`. A file with no category loads as `other`.

Thirty-two grooves are summarised from the [Groove MIDI Dataset](https://magenta.tensorflow.org/datasets/groove) (Google LLC, CC BY 4.0). Each take was a 4/4 beat, not a fill. Timing is the median offset of that step across the bars, weighted by how hard the hit was. Velocity is the weighted mean, then scaled around the take's usual hit and limited to 50–150%. Takes whose tempo moved, or whose pocket would not sit still, were left out. The MIDI files are not in this repo. See [NOTICE](../NOTICE). Drummer ids are anonymous. This project does not guess which named player is which id.

The dataset's authors thank Dillon Vado, Jonathan Fishman, Michaelle Goerlitz, Nick Woodbury, and Randy Schwartz, with more drumming from Jon Gillick, Mikey Steczo, Sam Berman, and Sam Hancock. Cite Gillick, Roberts, Engel, Eck, and Bamman, "Learning to Groove with Inverse Sequence Transformations", ICML 2019.

Drummers 4 and 6 are not in the 32. Their steady takes were either very short or too close to a feel already kept.

## Swing

MPC swing moves only the off-16th. 50% would be straight. The tick is the nearest value of (swing percent of an eighth note) minus a straight 16th, at 960 PPQ.

- **Swing 54%** — A light MPC swing. Every off-16th is 19 ticks late, with no accent change. Research, Groove 1.0.
- **Swing 58%** — The same idea, 38 ticks late. Research, Groove 1.0.
- **Swing 62%** — Deeper MPC swing, 58 ticks late. No accent change. Research, Groove 1.0. This is the hardware-checked preset.
- **Swing 66%** — Heavy MPC swing, 77 ticks late. Research, Groove 1.0.
- **Swing Behind 110** — The whole bar sits late, snares included. Swing that leans back instead of rushing the downbeat. Groove MIDI Dataset, drummer10, jazz/swing, 110 BPM, `drummer10/session1/9`.
- **Swing Easy 110** — A looser medium swing. The beat leans early and a few of the in-between notes lean late. Groove MIDI Dataset, drummer10, jazz/swing, 110 BPM, `drummer10/session1/10`.
- **Swing Fast 185** — A fast ride. Downbeats a little early, the & a little late, and the other 16ths left alone. Groove MIDI Dataset, drummer1, jazz/swing, 185 BPM, `drummer1/session3/2`.
- **Swing Hats 90** — Rock hats with a clear 16th swing. Off-16ths are about 50 to 70 ticks late and the downbeats are a little early. Groove MIDI Dataset, drummer9, rock, 90 BPM, `drummer9/session1/28`.
- **Swing Ride 120** — A deeper ride. The & is very late, and some of the next 16ths are pulled back toward it. Groove MIDI Dataset, drummer9, rock, 120 BPM, `drummer9/session1/20`.

## Shuffle

- **Blues Shuffle** — Slow blues. The off-8ths are about 90 to 130 ticks late. Accents barely move. Groove MIDI Dataset, drummer5, blues/shuffle, 72 BPM, `drummer5/session1/17`.
- **Early Shuffle** — Shuffle on a 16th grid. The last 16th of each beat is pulled early, toward the triplet. Groove MIDI Dataset, drummer1, rock/shuffle, 125 BPM, `drummer1/session1/51`.
- **Garage 2-Step** — Swung hats at the same 58% as Swing 58% (38 ticks), with the snare on beats 2 and 4 pushed 28 ticks early, about 14 ms at 130 BPM. Research sketch, not a transcription and not from the dataset.
- **Orleans Shuffle** — A small New Orleans shuffle. The grid only leans a little, and the accents do more of the work. Groove MIDI Dataset, drummer5, neworleans/shuffle, 104 BPM, `drummer5/session2/9`.
- **Purdie Shuffle** — A Purdie-shuffle *pattern* played by drummer1, not a Bernard Purdie recording. Off-8ths land about 110 to 140 ticks late, and the backbeats are a hair early. Groove MIDI Dataset, funk/purdieshuffle, 130 BPM, `drummer1/session1/239`.
- **Rock Shuffle 92** — A heavier shuffle. Off-8ths are about 110 to 150 ticks late. Groove MIDI Dataset, drummer3, rock, 92 BPM, `drummer3/session2/24`.
- **Shuffle Eighths** — An even triplet shuffle. The off-8th is 160 ticks late, on the third eighth-note triplet. Research, Groove 1.0. Not a recorded take.

## Jazz

- **Fusion Push** — The whole ride sits early, and the downbeats are much louder than the ghosts. Groove MIDI Dataset, drummer7, jazz/fusion, 96 BPM, `drummer7/session2/115`.
- **Jazz Funk Push** — Every 16th is early, roughly 30 to 50 ticks. Groove MIDI Dataset, drummer1, jazz/funk, 116 BPM, `drummer1/session1/4`.
- **Jazz Pocket 120** — Downbeats early, and the & of beats 2 and 3 late. Groove MIDI Dataset, drummer3, jazz, 120 BPM, `drummer3/session1/15`.
- **Jazz Ride 102** — A medium ride. Downbeats early. The swung notes land late on the & or early on the next 16th. Groove MIDI Dataset, drummer1, jazz, 102 BPM, `drummer1/session1/47`.
- **Jazz Sixteenths** — Swung sixteenths. Everything is a bit late, and the last 16th of the beat is later still. Groove MIDI Dataset, drummer3, jazz, 105 BPM, `drummer3/session1/8`.

## Hip hop

- **Half-Time Pocket** — The half-time snare on beat 3 is 35 ticks late. The other steps barely move. Groove 1.0 factory preset.
- **Heavy Push 75** — The whole bar is early, snare included. Groove MIDI Dataset, drummer7, hiphop, 75 BPM, `drummer7/session2/87`.
- **Laid-Back Hip-Hop** — Hand-set pocket from Groove 1.0. Beats 2 and 4 are 31 and 38 ticks late, and the other 16ths sit behind the grid. Not a transcription. Research.
- **Laid Groove 87** — A light lay-back all the way through the bar. The pair to Pushed Groove 87: same kind of beat, the other side of the click. Groove MIDI Dataset, drummer8, hiphop/groove6, 87 BPM, `drummer8/eval_session/6`.
- **Pushed Groove 87** — Hats ahead of the snare. The backbeat is closer to the click than the notes around it. Groove MIDI Dataset, drummer7, hiphop/groove6, 87 BPM, `drummer7/eval_session/6`.
- **Slow Hip Hop 70** — Almost straight, with loud backbeats and one quiet late pickup. Groove MIDI Dataset, drummer8, hiphop, 70 BPM, `drummer8/session1/23`.
- **Spare Hip Hop** — Early kicks, a snare closer to the beat, and several steps left empty. Groove MIDI Dataset, drummer5, hiphop/groove6, 87 BPM, `drummer5/eval_session/6`.
- **Swung Hip Hop** — Early kicks, late "e"s, snare almost on the beat. Groove MIDI Dataset, drummer8, hiphop, 94 BPM, `drummer8/session1/14`.

## African

- **Afro Cuban 105** — A forward Afro-Cuban grid. The off-16ths are earlier than the beat. Groove MIDI Dataset, drummer1, afrocuban, 105 BPM, `drummer1/session1/183`.
- **Afrobeat Drive** — A real afrobeat hat. Almost every 16th, including the downbeat, is about 20 ticks early. Groove MIDI Dataset, drummer1, afrobeat, 94 BPM, `drummer1/session3/11`.
- **Afrobeat Push** — Hand-set sketch. Off-16ths sit 16 to 24 ticks early, beats 2 and 4 are 16 ticks early, and beat 1 stays put. Not a measured corpus and not a transcription. Research. The dataset afrobeat take is Afrobeat Drive.
- **Bossa Push** — Only the 8ths speak, about 20 to 30 ticks early. The off-16ths are empty. Groove MIDI Dataset, drummer5, latin/brazilian-bossa, 127 BPM, `drummer5/session1/1`.
- **Jembe SML** — Short, medium, long, from Polak, Music Theory Online 16.4 (2010), the manjanin lead-jembe mean 27:33:40. Strokes fall at the start of the beat, 19 ticks after the 2nd 16th, and 96 ticks after the &. The 4th 16th is neutral. The louder first stroke is shading; the published result is the timing. Research.
- **Samba Ahead** — The paper's average samba. The 3rd 16th is 28 ticks early and the 4th is 23 ticks early, from the low, mid, and high spectrum means in Naveda, Gouyon, Guedes, and Leman, Journal of New Music Research, 2011. Gouyon 2007 reported the same early pair. No accent change. The downbeat stays put. Research.
- **Samba Lean 89** — A played samba with that same shape, only stronger. The 1st 16th is nearly on time and the 3rd and 4th are about 50 to 60 ticks early. Groove MIDI Dataset, drummer5, latin/brazilian-samba, 89 BPM, `drummer5/session1/3`.
- **Samba Reggae** — Every 16th is early, and the later ones in the beat are earlier still. Groove MIDI Dataset, drummer5, latin/brazilian-sambareggae, 96 BPM, `drummer5/session1/12`.
- **Songo Push** — The & of the beat is the early note. The downbeat is early too, but less. Groove MIDI Dataset, drummer8, latin/brazilian-songo, 120 BPM, `drummer8/session2/35`.

## Funk

Straighter rock, funk, reggae, and second line. The push or the layback is the point.

- **Funk Pocket 105** — A funk hat with a late "a" and a backbeat that sits a little late. Groove MIDI Dataset, drummer8, funk/groove2, 105 BPM, `drummer8/eval_session/2`.
- **Funk Push 84** — The whole bar is early, especially the & of beat 1. Groove MIDI Dataset, drummer7, funk/groove5, 84 BPM, `drummer7/eval_session/5`.
- **Lazy Backbeat** — Beats 2 and 4 are about 35 ticks late. Everything else is nearly straight. Groove 1.0 factory preset.
- **Orleans Funk** — Second-line hats. Downbeats on the grid, off-16ths about 30 to 48 ticks late. Groove MIDI Dataset, drummer8, neworleans/funk, 90 BPM, `drummer8/session2/19`.
- **Pushed Hats** — The in-between hats lead the beat by about 8 to 22 ticks. Groove 1.0 factory preset.
- **Reggae Drop** — Sparse reggae 8ths, played early, with a couple of late pickups in the back half. Groove MIDI Dataset, drummer1, reggae, 78 BPM, `drummer1/session1/184`.
- **Rock Layback** — Straight rock 8ths, all of them about 35 to 50 ticks late. Hundreds of bars of the same pocket. Groove MIDI Dataset, drummer2, rock, 110 BPM, `drummer2/session1/1`.

## Other

- **Drunk** — Wide, uneven pushes and lays. The loose one. Groove 1.0 factory preset.
- **Straight Humanised** — Tiny wobble and small accents on a straight 16th grid. Groove 1.0 factory preset.

## Building them again

`tools/import-gmd` reads `info.csv` from a checkout of the MIDI-only dataset. Put that checkout under `data/`, which git ignores. The tool writes a candidate report. It does not download or commit the dataset. The 32 files in `grooves/` are the chosen templates. Each file's `credit` names the performance id.
