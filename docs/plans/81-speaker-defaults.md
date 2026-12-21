# PF1007 #81 round B: boot mixer preset and diag tones

## Goal

After boot, with no userspace mixer program, the speaker route matches the validated CAND1 state at headphone volume 32. The external amplifier stays off until a stream. The dev-console hook can play the designer's clean tone, one hard-stop control, and a silence hold. It does not become a player.

## Wrong if

- A board without the two DT properties changes register state.
- The preset writes a DAPM power bit or moves PH9.
- The new patch needs fuzz or an offset when applied after the three existing light/speaker patches.
- The diag hook grows a decoder, an asset list, or a shipped test symbol.

## Verified before coding

Linux 6.12.113. `soc_probe_component()` calls `.probe`, then `snd_soc_dapm_add_routes()`. Path connect is read there by `dapm_connect_mixer()` → `dapm_set_mixer_path_status()` and by `dapm_connect_mux()`, not by `dapm_new_widgets()`. The analog driver adds its headphone and mixer routes inside `.probe`, so the analog write goes at the top of that function. The digital codec's flat regcache is the same object DAPM reads; the analog PR regmap has no cache. `snd_soc_runtime_ignore_pmdown_time()` is true because no component in this chain sets `use_pmdown_time`.

Lesson for the next session: `~/.grok/lessons/pf1007-frame/dapm-probe-preset.md`. Mixer connect is read in `snd_soc_dapm_add_path`, and the analog codec adds those routes inside `.probe`.

## Steps

1. Patch `pf1007-speaker-defaults.patch` last in the series, plus the two dtsi properties.
2. Assert the sound chain and the light driver are built in.
3. Align `pf1007-snd` and `pf-hw-test diag` with the clean, hard-stop, and silence tones.
4. Document the contract, the preset table, and the crackle notes.
5. Run the cheap checks only.
