# 09 – Same picture, less work for the PC

2026-12-27, branch `optimize-2.0`. The look of 2026-12-26 is locked; the only wanted change is the fix for the boxes at the horizon
(`tick_reach` in `src/spike/spike_stream.cpp`). Everything else had to give **exactly** the same lights.

## How it is proven

- `tests/bench_tool` flies the whole plugin in the stand-in for X-Plane, always the same way: a huge city (Los Angeles), a user's flight
  over Paris at 11 km, a small town, dark countryside, and from one city to the next.
- `exact`: a fixed clock. Every frame gets one number made of every light on screen (place, strength, colour, size of the group). Two
  versions with the same file show the same picture in every frame.
- `time`: real time. What every frame costs on X-Plane's main thread, loading, memory, files. `LG_BUSY=n` starts threads that keep the
  memory busy, as X-Plane does: that is most of what the plugin costs in the real sim.
- ctest `flight_j` / `flight_j_all`: the same flight with and without the walks going past pieces that cannot change (see below).

It cannot measure the graphics card, what X-Plane itself does with the lights, or the real picture. That takes a flight.

## What ran before, and what changed

| Where | Before | Now |
|---|---|---|
| Every frame: which piece shows what | thousands of pieces looked at several times a second, nearly all with nothing to do | each piece knows how far the camera may go before something can change (`Node::due`), and is left alone until then |
| Every frame: fades, unloading, glow | went through all pieces, one memory access each | small side-by-side lists; pieces with nothing to unload are skipped until a known time |
| Every 10 s: the status lines in the log | all pieces counted in one frame, up to 3 ms | 256 a frame |
| Reading an area | the ground file unpacked twice, overlays read whole, half a million road ends in a hash map | unpacked once, only the start of files without roads, one sorted list, a faster unpacker |
| Memory: the lamps | 12 bytes in every size of piece | bigger pieces point into the smaller ones with 2 bytes a lamp (`fold`), only if every lamp comes back bit for bit |
| Memory: X-Plane's library lists | 39 MB of text | 7 MB: kinds of files that are never asked for are only counted |
| Start of X-Plane | stood still for 1.2 s while the light files of the last flight were deleted | the folder is moved aside, a worker deletes it later |

Mistakes found on the way (also in 2.0) and fixed: six places logged from background threads, but X-Plane may only be called from its
main thread; one thread at the start and one when a web page opens were not waited for when the plugin ends.

## Fixed numbers, tried one by one (Paris)

| Number | Is | Tried | Result |
|---|---|---|---|
| background threads | 3 | 2, 5 | first load 87 s with 2, 52 s with 3, 49 s with 5: the last 3 s are not worth two more threads next to X-Plane |
| far tiles looked at every 4th frame | from 25 km | 5 km, never | no difference: pieces at rest cost nothing |
| near tiles without work | after 15 m | 4 m, 60 m | no difference |
| pieces checked for unloading a frame | 512 | 128, 2,048 | no difference |
| files kept after use | 15 s | 5 s, 60 s | no difference in this flight |
| time for the walk in a frame | 1.5 ms | 0.5 ms, 6 ms | no difference |

Not touched, because they depend on the real X-Plane and cannot be tested outside it: files in the air at once (6 and 24), changes a
frame (48), the time X-Plane's own calls may take in a frame (2.5 and 4 ms). Those that decide what is seen (distances of the levels,
fade steps, tile depths) are part of the look.

## Tried and dropped

- Not writing light files again that come out the same: that is only 0.2 to 1.4 % of them.
- A slower round for unloading files: files came a little later, so not the same picture in every frame.
- A separate memory heap for the background threads: no gain.
- Joining the checks of pieces that wait in reserve while the camera stands still: only helps a parked outside view.

## Known, not changed (it would move lights)

- X-Plane's library regions include the tiles on their border; LumenGrid goes by the middle of a tile and leaves out the last row in the
  east and north.

## Flat angles (2026-12-28)

From low cameras the far city was a white band: from 172 m over Los Angeles, 110 degrees wide, about 24 lamps fall on each pixel at 8 to 26 km. Now a far lamp may show only a part of its light when it is seen flat (`spike::flat_share`, from an eighth to all of it; from 6 degrees down on nothing changes). No lamp moves.

- Outside (`fixed_lights`) the files stay as they are, and lamps go off or on by the values of the four corners (`LightFx::thin`), one small step a frame.
- In the aircraft the lean files are written with the right strength for the middle of the way ahead, and an eighth more or less of their lamps follows the angle (`LightFx::off_dataref`). `spike::even_out` makes up for chance in pieces with few lamps.
- Drawing model, the same view before and after: 61 to 90 % of the area at 8 to 26 km burnt out, now 4 to 18 %. From 35 km up: the same.
- Price: more ANIM blocks in the far files. What they cost in X-Plane is not measured.
- `flight_0123567` ("the city stays as it is while the camera swings") depends on the load of the PC: the build before gives 0.04 alone and up to 0.058 with other tests beside it (limit 0.05). Run the tests four at a time.

## Jumps of the aircraft: the slider of a replay (2026-12-29)

A user's video: low over Los Angeles in a replay, 110 degrees wide. After every pull at the slider whole blocks of lights towards the horizon got brighter or dimmer, one after the other, for 4 to 5 s. The cause: the lean files were let go at once (the camera moved with the aircraft, so it did not count as a camera that swings), each piece showed its far file, written for some older place, and seconds later the new lean file. Two changes for each piece, and up to 1.7 times the lights held meanwhile. Now:

- A jump is noticed by what the speed of the aircraft does not explain (`kLeapM`, `kDragMs`). What is shown stays until the new lean file is there, unless its light is more than 1.6 times off.
- Pieces that leave the ring close by wait for their lean file too, instead of going by way of the far one. That also holds in normal flight.
- After a jump: first what looks most wrong, then the rest of the view, then what is out of view. Fades take 0.8 s, for pieces clearly off 0.4 s.
- Files already written, waiting to be loaded, no longer take the places of new ones in the queue.
- `spike::even_corners`: two files for one flat view could be 1.6 times apart, by chance of which lamps stay on. Now both give what `flat_share` leaves.

Measured with `flight_r` (seven jumps of 300 m to 5 km and one slow pull, the picture worked out as X-Plane shows it, 12 frames a second, 21 files loaded in a frame):

| 1.5 to 3 s after a jump | before | now |
|---|---|---|
| light that is not yet as it stays | 10 to 11 % | 2 % |
| squares of 24 x 24 pixels that still change | 125 to 134 | 23 to 26 |
| most lights held, against afterwards | 1.66 to 1.74 x | 1.32 to 1.40 x |

Over the real Los Angeles (`LG_CACHE`, the user's settings), areas that still change 2 s after a jump: 130, 71, 148 and 116 before, 18, 40, 49 and 48 now (1, 2.6, 4 and 2 km).

Speed (`bench_tool`, la-low, old and new side by side, twice): low flight 0.44 and 0.46 ms a frame before, 0.41 and 0.42 now, with 1 to 2 % fewer lights; on the ground the same. In the 12 to 14 s after the camera is put somewhere else about 0.1 ms more.

What cannot go away: X-Plane takes about 250 files a second, and a jump of some kilometres needs 300 to 500 of them.

**Known and open:** `flight_0123567` and `flight_01234` can fail at "the city stays as it is while the camera swings" (limit 0.05 lights a second that go off or on again). An earlier version of this page and commit 92650c8 say the change for jumps causes it. That is not settled: in four more runs each, with X-Plane open beside them, the version before the change gave 0.052 to 0.058 and this one 0.039 to 0.061 (part "low, 1,500 m, 2 km/s"). Version 2.1 gave 0.058 there and 0.066 in "up and down, 0.8 to 5.8 km", also beside X-Plane. To be repeated on a quiet PC.

## Turning the outside camera around the aircraft (2026-12-29)

The lean files were written only for where the camera is now, so every turn around the aircraft wrote and swapped them again. Now, while the camera stays within 1 km of the aircraft (`kLeaveM`), they are written for every place around the aircraft where it was in the last minute (`Ring`, `tick_ring`), and what is shown stays until that file is there. The hills are not used to leave lamps out of these files.

Over the real Los Angeles (`flight_s`, `LG_WAYS`, `LG_CACHE`), light that changed within half a second, and squares of the picture that changed:

| Way of the camera | before | now |
|---|---|---|
| mouse, 100 m from the aircraft | 0.55 %, 2.7 | 0.28 %, 0.7 |
| mouse, 300 m | 1.43 %, 16.0 | 0.31 %, 1.4 |
| wheel, 150 to 800 m | 1.24 %, 21.4 | 0.25 %, 1.7 |
| parked, mouse at 100 m | 1.04 %, 3.3 | 0.12 %, 0.4 |

Normal flight is unchanged. A climb in the cockpit still changes 0.75 %, 8.6 squares, before and now. The cost in time was not compared with `bench_tool`.
