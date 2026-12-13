# Contributing to Open705

[中文](CONTRIBUTING.zh.md)

Thanks for helping. This firmware runs on radios people use on the air, so every code change has to be built and
tried on a radio before it is reviewed. Following these rules saves you and us rounds of review.

## 1. Issues help most

A clear bug report, an idea, a design suggestion or a description of a fix is usually worth more to us than a pull
request. We would rather have a good issue than an AI-generated pull request: we fix and test on our radios anyway,
and reviewing code nobody ran costs more than writing it. If you do send code, sections 2 to 7 apply.

- For a bug: the radio's version (E, J, ...) and stock firmware version, the Open705 release, what you did, what
  you expected, what happened. A screenshot (`tools/ic705_update.py --shot`) or a photo of the screen helps.
- For a fix you found (yourself or with an AI assistant): open a **Proposed fix** issue with the cause and a sample
  diff. We build it in, test it on our radios and credit you; no pull request needed.
- For a feature: what you want to do on the radio, not only how it should be built. A new feature is agreed in an
  issue before anyone writes the code; a pull request for a feature nobody agreed on is closed.
- Something declined in a review (a feature, a setting, a behaviour) stays out. Don't bring it back in another pull
  request; if you think it should be reconsidered, say why in an issue.

## 2. Only tested pull requests

- Open a pull request only when the checks in sections 3 and 4 are done, and say in the description how you tested
  it. Until then, keep the work on a branch of your fork.
- A pull request that was not tried on a radio is closed, whatever else it has (a build, host tests).
- Drafts are not reviewed, and a draft is closed automatically 7 days after it was opened. Open a new pull request
  when it is tested.
- Pull requests go to `develop`. `main` only takes the releases, merged by the maintainer; a pull request to `main`
  is closed automatically.

## 3. Build with the repository's build

- Build with `python3 build.py` ([README](README.en.md#building)). It fetches the compilers the firmware is tested
  with: GNU Arm Embedded 9-2020-q2-update for the ARM and the pinned
  [sharc-toolchain](https://github.com/va3bpf/sharc-toolchain) commit for the SHARC.
- The whole build must finish with **no new warnings**, and the host tests must pass (`python3 build.py --test`).
- Don't change the build, the link scripts or shared code to make another toolchain work. If you need that, open
  an issue first.

## 4. Test on a radio

- Put your build on the card (`python3 tools/ic705_update.py build/card/IC-705/*.BIN --boot`, then `--run`; see
  [docs/card.md](docs/card.md)) and use the feature the way a user would: the keys, the dials, the screens, the
  result on the air.
- **Transmit only into a dummy load, at low power**, until the change is known to be clean, and within your
  licence.
- Check what your change touches nearby, for example the other modes, the band scope, Bluetooth, or what the radio
  does after switching off and on.
- If something is saved (`SETTINGS.BIN`, `CALLLOG.BIN`), switch the radio off and on and check that it is still
  there.
- Write the test in the pull request: the radio, what you did and what you saw. If it needs a signal you don't have
  (a repeater, a reflector, a digital mode), say what you used instead, for example a second radio or a hotspot.
- Host tests (`src/tests`) are welcome in addition, never instead.

## 5. One change per pull request

- Branch from the current `develop` and send the pull request to `develop`.
- One feature or one fix per pull request. Don't stack unrelated changes, and don't carry the commits of your other
  pull requests. If a change really needs another one first, say so and keep it as small as possible.
- Leave out changes that are not part of it: formatting of untouched code, unrelated documentation.

## 6. What the change must keep

- **The radio's own memory**: Open705 never writes the radio's flash or its EEPROMs (they hold the stock firmware
  and the radio's calibration). A change that writes either is not accepted.
- **The hook** (`hook/`): it runs before anything else and a fault there can leave a radio that does not start.
  Changes to it are agreed in an issue first, and tested in the emulator and on a radio, including both ways back
  to the stock firmware (holding POWER, no card).
- **Code style**: the style of the file you change. Comments say what the code does and why, in plain words;
  register-level code names the registers and what each value means.
- **Saved data**: say which fields of `SETTINGS.BIN` (`src/rtos/settings.h`) or other card files you use. Files
  saved by an older version must keep working (convert them); going back to an older version does not need to work.
- **Documentation**: a change users can see goes into both READMEs (`README.md`, `README.en.md`), and into both
  installation guides (`docs/install.zh.md`, `docs/install.md`) if it changes installing.

## 7. Licence and sources

- Contributions are accepted under this repository's licence, MIT ([LICENSE](LICENSE), [NOTICE.md](NOTICE.md)).
- Don't add code or data you may not share under it: nothing from Icom's firmware (no code, tables or images taken
  from it, no `FPGA.BIN`, no `.dat`), nothing copied from projects with an incompatible licence. Name the source of
  anything you ported.
