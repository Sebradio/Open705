<!--
Thanks! Please read CONTRIBUTING.md first. A clear issue (bug, idea, design or fix described) often helps more than
a pull request, and we would rather have one than an AI-generated pull request.
Open it only when the checklist is done and it was tested on a radio: untested pull requests are closed, drafts
are closed after 7 days, and pull requests to main are closed. A new feature needs an agreed issue first.
-->

## What and why

<!-- One feature or one fix. What it does for the user, and why. Link the issue: "Fixes #123". -->

## How it was tested on a radio

<!--
The radio (IC-705 E, stock 1.40, ...), what you did and what you saw.
Transmitting: into a dummy load, at what power.
If it needs a signal you don't have (repeater, reflector, a digital mode), what you used instead.
If something is saved: what you checked after switching the radio off and on.
-->

## Saved data

<!-- Fields of SETTINGS.BIN or other card files used, and how older files are converted. "None" if nothing is saved. -->

## Checklist

- [ ] Based on the current `develop`, sent to `develop`; no commits of other pull requests
- [ ] Built with `python3 build.py --test`: no new warnings, host tests pass
- [ ] Put on the card and tested on a radio, as described above; transmitting only into a dummy load
- [ ] Writes neither the radio's flash nor its EEPROM; `hook/` changes agreed in an issue first
- [ ] Code style of the file changed; comments say what and why
- [ ] READMEs (and installation guides, if installing changes) updated, in both languages, if users can see the change
- [ ] Nothing from Icom's firmware, nothing I may not share under the MIT licence
