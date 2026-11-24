# Vectorpoint

A tactical first-person shooter for Windows, written in C++20 with Direct3D 11 featuring custom operators, high-end PBR/SSR/Volumetric graphics, a 3D map builder, weapon skins & custom wraps, customizable keybindings, and motion-captured tactical movement.

## Vectorpoint vs Humanoids

You and your squad (SOLO to FOUR in the main menu: you plus up to three AI soldiers) take on the Humanoids - AI robots,
three Patrol Bots for every squad member, that patrol the map and guard their charging stations (the other robot
frames and the four-legged robot dogs are in the code but switched off for now). They fight as a team: a robot that
spots you calls it out to the robots near it, which come at you from different sides; two on one, the second swings
round to your flank; hurt or reloading, a robot falls back out of your sight (behind walls or a charging cabinet) and
comes back out; and robots near a station under fire go after whoever is shooting it. Each robot has its own station: its
battery runs down (faster in a fight) and it walks back to recharge, and a destroyed robot is rebuilt there. Shoot a
station down (about a magazine) or burst an HE grenade at it (one grenade); a robot whose station is gone is not
rebuilt and runs flat. With every station destroyed the shield on the robots' flag drops: carry the flag to the
extraction point (the green ring) to win. The squad respawns from a shared pool; it loses if it is wiped out with none
left, or when the ten minutes run out. The main menu shows your operator facing a Humanoid robot; OPERATORS picks your soldier (Vectorpoint) and the robots' frame (Humanoids). TEST PLAY (under PLAY) starts the same match with the robots holding fire, to walk the map and look at them. `--classic` still plays the old 5v5 bomb rounds.

## Build and run

Needs Visual Studio 2019, 2022 or 2026 (the C++ build tools) on Windows. From the project folder:

```
build.bat
build\Vectorpoint.exe
build\VectorpointTests.exe
```

Run `build.bat` with this folder as the current directory. The first launch bakes the level lighting (a few seconds) into
`levels/cache/`.

## What is in the repository

| Folder | Contents |
| --- | --- |
| `src/` | The game: simulation (`sim.cpp`), renderer (`renderer.cpp`, `scene.cpp`, `hud.cpp`), models and animation (`gltf_model.cpp`, `motion.cpp`), audio, editor |
| `third_party/` | Open-source code the C++ asset tools use (licences alongside): ufbx (FBX reading), xatlas (UV unwrapping and packing), meshoptimizer (mesh simplification) |
| `tests/` | `sim_tests.cpp`: simulation, movement, motion capture, assets |
| `tools/` | Asset pipelines. In C++ (`tools\build_tools.bat` builds them into `build\tools\`; run them from this folder): characters (`charbuild.cpp`: rig, skin weights and texture bakes), weapons (`wpnbuild.cpp`), maps (`mapbuild.cpp`), the robot dog (`dogbuild.cpp`), the charging station (`stationbuild.cpp`), mocap (`motionbuild.cpp`), humans (`humanbuild.cpp`), textures (`texbuild.cpp`). The custom AR-15 (out of play) was built once in Blender; its builder is retired and only the finished model is kept |
| `models/maps/backrooms/` | The backrooms map model (a free model, lighting baked into its textures): `source/` and `textures/` as supplied, `game/` the game's copy made by `tools/mapbuild.cpp`, which also writes `levels/backrooms.lvl` - the collision boxes (walls and furniture measured off the model), ceiling lights, spawns and bomb sites the game plays on while it draws the model |
| `models/props/station/` | The Humanoids' charging station, intact and wrecked, built by `tools/stationbuild.cpp` (glowing panels are `*_Emission` materials; colours and ray-traced occlusion baked into one texture) |
| `models/characters/` | The 11 soldier models (Tripo sources), the Humanoids' robot frames (`robots/humanoid_robot`, "Patrol Bot", the only one in play for now: an ASCII FBX kept gzipped (read directly), its ten materials baked to one texture set; `robots/robot_1`, "Rivet": an FBX with four PBR texture sets; `robots/robot_2`, "Strut": one rigged mesh of rigid parts with one texture set; `robots/g1_robot`, "Chrome": a GLB of rigid links in plain colours, stood up and with the maker's chest lettering left out; the soldiers are Vectorpoint), the robot dog (`robots/robot_dog`: one static mesh that `tools/dogbuild.cpp` splits into the rigid parts the game poses), and their rigged versions in `soldiers/` |
| `models/weapons/urban_strike_weapons/` | Weapon models added for the game (sources); `tools/wpnbuild.cpp` converts them into `models/weapons/models/<gun>/` (FBX through ufbx, GLB and OBJ read directly), with a normal map and an occlusion / roughness / metal map per material for the weapon shader. Each gun's entry also lists which materials take a skin or wrap (the whole gun with its sights, optics, grips and suppressor; the rounds, trigger and glass keep their own look), its sights (irons, ACOG or holographic) and any texture repairs |
| `models/weapons/models/ar15_custom/` | The custom AR-15 (our own model, not in play) |
| (gun sources) | The M4, custom AR-15, Tactical M4, MP7, Fennec .45 and sniper rifle are free models by individual creators (Roblox / Sketchfab); the names inside the files are plain part names |
| `models/weapons/models/nade_*` | The frag, flashbang, smoke and molotov: CC BY Sketchfab models made into weapon models by `tools/nadebuild.cpp` (credits in `models/weapons/CREDITS.txt`) |
| `humans/human.bin` | Editable MakeHuman bodies (CC0), used for the first-person arms |
| `mocap/` | 100STYLE motion capture (CC BY 4.0) and the packed `motion.bin` |
| `sounds/`, `textures/` | CC0 sound effects and Poly Haven material scans |
| `levels/` | Level files: `backrooms.lvl` (a `model` line names what is drawn), `downtown.lvl` (the town map, built from the editor's town kit; written once by `makeDowntownLevel` in `src/level.cpp` via `Vectorpoint.exe --write-downtown`; open it in the editor like any level) and `dev_testroom.lvl` (a prototype test room) |

## Not in the repository

- **Counter-Strike weapon models**: removed from the project. The M4 and the custom AR-15 have their own models in the
  repository; the pistol, knife, incendiary, C4 and defuse kit draw the game's built-in stand-in models until custom ones are added.
- `humans/source/`: the MakeHuman source packs, re-downloadable from the links in `humans/CREDITS.txt`.
- `levels/cache/` (rebuilt on launch).
- de_dustyard: no longer a map in the game. Its layout stays in the code only as the fixture the automated tests play on.

## Credits

See `sounds/CREDITS.txt`, `textures/CREDITS.txt`, `models/props/CREDITS.txt`, `models/weapons/CREDITS.txt` (the grenades), `humans/CREDITS.txt` and `mocap/CREDITS.txt`. The 100STYLE motion
capture is CC BY 4.0: credit "The 100STYLE Dataset - Ian Mason" in any release.
