# SSIM tests at fixed locations

`tools/bench/ssim_suite.py` compares the native renderer with the emulated one,
and with its own earlier output, at locations you choose. Every test frame is
deterministic: the same game moment, camera and renderer state on every run.

## How a test frame is made

A location is an exact save of the game (`snapshot.cpp`) plus a camera pose.
For each location the suite:

1. quick-loads the level (`--quick_launch_level`, with
   `--quick_launch_fast_title`; the level runs about 6 s after launch),
2. freezes the world with the photo mode's pause (characters, AI, physics,
   particles and the clock stop; the HUD is hidden),
3. loads the location's snapshot under the frozen game,
4. sets the free camera to the recorded pose,
5. captures the presented frame with the native renderer, switches to emulated
   and captures again.

Measured in Land of Chocolate: a frozen frame does not change over 3 s in
either renderer, a snapshot reproduces its frame pixel for pixel after the
world ran on, and two launches give identical native shots (SSIM 1.0 against
the baseline).

## Recording locations

```sh
python tools/bench/ssim_suite.py record LAND_OF_CHOCOLATE
```

Walk the family to the spot you want, fly the free camera (F6) to the shot and
press F11. Levels load their sections from triggers along the path, so walk
there: a teleport (F9 or the debug menu) can land where nothing has loaded.
The game freezes, saves `tests/ssim/<LEVEL>_<n>.snap` and appends an entry to
`tests/ssim/locations.toml`. F8 unfreezes. Rename entries in the TOML freely;
`snapshot` names the file.

A level's spawn can be recorded without playing:

```sh
printf 'level\nwait 60\nfreeze on\nrecord\n' > seed.txt
python tools/bench/ssim_suite.py --game-arg=--test_location_dir=tests/ssim \
    script LAND_OF_CHOCOLATE seed.txt
```

In Land of Chocolate that frame is the opening cutscene: the quick launch skips
movie files, not the cutscenes the engine plays.

`tests/ssim/` is not tracked: snapshots are large (about 65 MB for the first in a
level, much less for the next ones, which share memory chunks) and only load
under a build whose own guest memory blocks sit where they did when the
snapshot was made (`snapshot::Fits`). If a build changes that layout, record
the locations again.

Record and run with the same boot path. A snapshot made after the slow title
screen, loaded after the fast one, restored a different camera manager (the
free camera then stopped) and drew without the ground, sky and scenery: native
keeps the static command buffers of the boot it ran, by address.

## Running

```sh
python tools/bench/ssim_suite.py run --update-baseline   # first time
python tools/bench/ssim_suite.py run                     # after a change
python tools/bench/ssim_suite.py run --level LAND_OF_CHOCOLATE --location LAND_OF_CHOCOLATE_2
```

It prints SSIM against emulated and against `tests/ssim/baseline`, writes the
shots and `results.json` to `tests/ssim/out`, and exits 1 if a location could
not load its snapshot or the world was not frozen at a shot. Each location
takes about 35 s. Extra game flags go
through `--game-arg=--gpu=vulkan`.

Before each shot the script runs `settle 3`, so the level and the snapshot's
scenery have finished streaming in. The game runs in a Windows job: it dies
with the harness, so an interrupted run leaves no `simpsons.exe` behind. A
run that reports nothing for 120 s counts as hung and is closed.
`--update-baseline` only saves a location whose native shot scores at least
0.8 against emulated; a lower score means a broken load, not a reference.

## The test script commands

The game runs `--test_script_file` line by line on the game thread and appends
each result to `<file>.status`, then `done` (`simpsons/src/test_script.cpp`):
`level`, `wait N`, `settle S`, `freeze on|off`, `camera x y z pitch yaw roll fov`,
`teleport x y z`, `renderer native|emulated`, `snapsave PATH`, `snapload PATH`,
`shot PATH` (PPM), `pose`, `record`. `level` waits until the players and the
camera have been there for 2 s with no world change: a quick launch first runs
a stand-in world for about 3 s. `shot` fails if a `freeze on` is in force but
the world is not frozen. `settle S` waits until the game has opened, read or
written no file for S seconds; music and dialogue (`audiostreams`) do not
count, since they stream the whole time. `ssim_suite.py script LEVEL FILE`
runs a file by hand.

## Known limits

- One snapshot load per launch. After a load, the audio worker stays blocked in
  a game callback, so the next freeze waits for an audio pause that never comes
  (also with the world unfrozen for 5 s). Not investigated further; it may
  also affect saving again after loading an exact save in play.
- About one snapshot load in three hangs or comes up without the level's
  scenery in both renderers. Rerun the location.
- SPR_HUB_1 (inside the house): native draws no room after the snapshot load,
  emulated does. Not investigated.
- Only D3D12 has been tried.
