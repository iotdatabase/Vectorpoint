Vectorpoint sound files
=======================

Put .wav files in this folder and restart the game. Any sound without a file keeps its built-in
synthesized version, so you can add recordings one at a time.

Variations
  Several takes of one sound play in turn without repeating:  step_concrete_01.wav, step_concrete_02.wav, ...
  (a name ending in _ and digits is a variation of the name before it). Names are not case-sensitive.
  Every play also gets a small random pitch change.

Format
  WAV: 8/16/24/32-bit PCM or 32-bit float, mono or stereo, any sample rate (44.1 or 48 kHz is ideal).
  Compressed WAV (ADPCM, MP3-in-WAV) is not supported.

Tips for good results
  - Use dry recordings (no echo or reverb baked in). The game adds room echo itself: tunnels and rooms
    ring, open streets don't.
  - Trim the silence at the start so sounds land exactly on time.
  - Mono is best for anything heard in the world (other players, impacts, footsteps). Stereo files are
    folded to mono when placed in 3D, and kept in stereo for your own gun and the interface.
  - Normalise to about -1 dB peak. The game sets the relative levels.
  - Only use sounds you have the rights to. Free sources include Freesound.org (filter by the CC0
    licence) and the free royalty-free bundles Sonniss releases for GDC each year.

File names the game looks for
-----------------------------
For a list like "a, b, c" the first file that exists is used.

Guns  (weapon names: glock18 usps p250 deagle mac10 mp9 nova galil famas ak47 m4a4 m4a1s awp
       classes:      pistol smg shotgun rifle sniper)
       The guns in play are usps, m4a1s, the SG 553 (uses the galil files) and the SCAR-20 (uses the awp files).
  shot_<weapon>, shot_<class>, shot            gunshot, close up (usps / m4a1s are the silenced ones: they only
                                               use shot_usps / shot_m4a1s, never a generic unsilenced shot)
  shot_distant_<class>, shot_distant           the same shot far away: dull boom and echoes, mixed in with distance
  reload_<weapon>                              the whole reload as one recording (overrides the three parts below)
  reload_magout_<weapon>, reload_magout_<class>, reload_magout     magazine out
  reload_magin_<weapon>,  reload_magin_<class>,  reload_magin      magazine in
  reload_bolt_<weapon>,   reload_bolt_<class>,   reload_bolt       bolt / charging handle / slide
  reload_shell_<weapon>, reload_shell          one shotgun shell going in
  pump_<weapon>, pump                          shotgun pump after loading
  draw_<class>, draw                           switching to a gun
  draw_knife, draw_grenade
  dryfire                                      trigger on an empty gun
  scope_in, scope_out
  knife_swing

Bullets
  bullet_crack, bullet_whizz                   a round passing close to your head
  impact_concrete, impact_metal, impact_wood, impact_dirt, impact_tile, impact_flesh, impact

Movement  (surfaces: concrete metal wood dirt tile; dirt is the sand of de_dustyard)
  step_<surface>, step                         one footstep
  land_<surface>, land, step_<surface>, step   landing from a jump or a drop

Grenades
  grenade_throw, grenade_bounce
  explosion_he, explosion_c4, explosion        close explosion
  explosion_distant                            far explosion layer
  flashbang, flash_ring                        the bang, and the ringing in your ears when blinded
  smoke_pop, molotov

Players
  hurt                                         you take damage
  body_fall                                    a player drops dead

Bomb
  bomb_beep, bomb_plant_start, bomb_planted, bomb_defuse_start, bomb_defused, pickup

Interface
  hit_marker, headshot_marker
  round_start, round_win_t, round_win_ct, round_end
  buy, buy_fail, clock_tick
