# Simulateur graphique Icom IC-705 (Open705 by Sebradio)

Lanceur graphique portable (**Windows + WSL2** ou **Linux**) pour tester virtuellement vos firmwares `.dat` (`705SDB40.dat`, `705E140.dat`) et vos fichiers de carte SD (`Open705-SD-install.zip` ou `BOOT.BIN`, `APP.BIN`, `DSPPROG.BIN`, `FPGA.BIN`) **avant** de flasher votre vraie radio.

Il s'appuie sur l'émulateur open-source [va3bpf/ic-705-emu](https://github.com/va3bpf/ic-705-emu) (licence MIT). **Aucun firmware propriétaire Icom n'est inclus dans ce dépôt.**

---

## 1. Installation unique de `ic-705-emu` (Linux ou WSL2 Debian/Ubuntu)

```sh
sudo apt install build-essential git ninja-build pkg-config python3-venv \
  libglib2.0-dev libpixman-1-dev libgtk-3-dev libfdt-dev \
  libslirp-dev python3-pil python3-pil.imagetk

git clone https://github.com/va3bpf/ic-705-emu.git ~/ic-705-emu
cd ~/ic-705-emu
bash build-qemu.sh
```

La compilation de QEMU (`v11.1.1` patché IC-705) prend environ 3 à 7 minutes et ne se fait qu'une seule fois.

## 2. Lancer le simulateur graphique

* **Windows** : double-cliquez sur `Lancer_Simulateur_IC705.bat` (nécessite Python 3 installé sous Windows).
* **Linux** : lancez `python3 open705_simulator.py`.

Dans l'interface :
1. Sélectionnez votre **`705SDB40.dat`** (généré localement par l'onglet **`Installation SD (1re fois)`** du [portail Web Open705](https://sebradio.github.io/Open705/)) ou votre **`705E140.dat`** officiel.
2. Choisissez **soit** votre archive **`Open705-SD-install.zip`** (tout est chargé en 1 clic), **soit** vos fichiers individuels `BOOT.BIN`, `APP.BIN`, `DSPPROG.BIN`, `FPGA.BIN`.
3. Cliquez sur **« Lancer le simulateur IC-705 »**.

La carte SD virtuelle FAT32 (`~/ic-705-emu/sd_sim.img`, 64 Mo) est construite automatiquement, puis la façade complète de l'IC-705 s'ouvre (écran tactile `480×272`, boutons, molettes, POWER, LEDs).

* Pour **`705SDB40.dat`**, le lanceur applique automatiquement un **appui court POWER (`0,05 s`)** et `RZA1H_USB_CABLE=0` afin que `hook.bin` démarre directement **Open705** depuis la carte SD virtuelle.
* Cochez **« Réinitialiser l'EEPROM virtuelle »** pour simuler un premier démarrage à froid.
* Fermez simplement la fenêtre de la façade pour arrêter la simulation.

## 3. Limites connues

* Idéal pour tester le bootstrap `705SDB40.dat`, `BOOT.BIN`, `APP.BIN`, les écrans LVGL, les menus et les mises à jour USB simulées (`tools/emu_test.py`).
* Ne simule **pas** la partie RF réelle, le PA, les DAC1/DAC2, l'audio, le Wi-Fi / Bluetooth / GPS ni le timing temps réel d'un relais DMR TDMA.
