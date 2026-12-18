# Open705 by F4JGF — Firmware Icom IC-705 avec TETRA (TMO / DMO) & Flasher Web USB

**[Flasher Web USB & Moniteur TETRA](https://sebradio.github.io/Open705/)** · **[Releases](https://github.com/Sebradio/Open705/releases/latest)** · [English](README.en.md) · [中文](README.md) · [Projet amont va3bpf/Open705](https://github.com/va3bpf/Open705)

Fork français et étendu de **[va3bpf/Open705](https://github.com/va3bpf/Open705)** pour **Icom IC-705**, démarrant depuis la carte microSD sans modifier le firmware d'origine (démarrage normal sur le firmware Icom en maintenant **POWER** ou sans carte SD).

> Projet indépendant à usage radioamateur et expérimental, non affilié à Icom. Aucun firmware propriétaire Icom (`705E140.dat`, `FPGA.BIN`) n'est distribué dans ce dépôt ni dans les releases.

---

## Nouveautés de cette version (`by F4JGF`)

### 1. Mode **TETRA (TMO + DMO)** intégré (réception seule, voix claire)
- **DSP SHARC dédié (`RX_TETRA`)** : filtre canal **25 kHz** (coupure I/Q 12,5 kHz) et flux discriminateur **48 kHz** calibré pour la modulation π/4-DQPSK à 18 ksym/s.
- **Détection automatique TMO + DMO** : `TetraDemod` + `libtetra` (TMO) et `TetraBurst` + `libtetra` (DMO) sur le processeur ARM.
- **Voix claire ACELP** : décodage **OpenACELP** (trames 30 ms / 240 échantillons à 8 kHz → 48 kHz) ; les réseaux chiffrés affichent uniquement la signalisation et le badge `ENC` (aucun module crypto embarqué).
- **Suivi d'appels TMO (`TetraFollow`)** : bascule automatique sur la porteuse trafic (TCH) d'un appel clair et retour sur la porteuse principale (MCCH).
- **Affichage complet des identifications** (carte, ligne et historique RX) :
  - `MCC-MNC` + code pays (**FR**, **CH**, **BE**, **DE**, **HAM**, etc.)
  - **LA** (Location Area), **CC** (Colour Code), **TS** (Timeslot), porteuse DL / TCH suivie, nombre de voisines
  - **TG (GSSI)** / destination individuelle, **SSI parlant** (avec résolution indicatif si présent dans `IDS.BIN`)
  - Messages texte **SDS**, statuts **SDS** et coordonnées GPS **LIP**
  - Mode DMO : Direct, Répéteur (`Rep`), Passerelle (`Gate`) et adresse de relais
- **Console USB (`ic705>`)** :
  - `voc tetra` — tableau de bord complet (cellule, fréquences DL/UL, charge, voisines, erreur de phase %, offset Hz, voix, SDS)
  - `voc tetra follow on|off`, `voc tetra dmo on|off`, `voc tetra reset`
  - `fm 422.1 tetra` — accord direct en mode TETRA
- **Compatibilité matériel** : inclut le correctif audio pour les IC-705 équipés de codecs **AK4951** (Open705 PR #61).
- *Note matérielle IC-705* : le synthétiseur LMX2571 du poste couvre la bande TETRA **400–470 MHz** (les fréquences 230–399,999 MHz ne sont pas accrochées matériellement).

### 2. Interface Web USB (**Flasher & Moniteur TETRA**)
Accessible directement dans Chrome / Edge (sans rien installer) sur **[sebradio.github.io/Open705](https://sebradio.github.io/Open705/)** ou en ouvrant `docs/index.html` :
- **Injection USB de tout fichier 8.3** dans `\IC-705\` (`APP.BIN`, `DSPPROG.BIN`, `BOOT.BIN`, `FPGATEST.BIN`, `IDS.BIN`, `WIFI.TXT`, etc.) avec vérification **CRC-32** et redémarrage automatique.
- **Téléchargement depuis GitHub Releases** (détection automatique de tous les fichiers publiés).
- **Gestionnaire `\IC-705\` en direct** (`ls` / `rm` avec protection sur les fichiers critiques).
- **Moniteur TETRA temps réel**, accord rapide, **capture d'écran LCD (`shot`)** en PNG et console USB `ic705>`.

---

## Installation rapide

### Première installation (une seule fois)
1. Suivez le guide d'installation Open705 ([docs/install.md](docs/install.md)) pour sauvegarder votre radio et installer le chargeur SD `705SDB40.dat` généré à partir de votre propre fichier officiel Icom `705E140.dat`.
2. Copiez `BOOT.BIN`, `APP.BIN`, `DSPPROG.BIN` (et votre `FPGA.BIN` extrait de `705E140.dat`) dans `\IC-705\` sur la carte microSD.

### Mises à jour suivantes (par câble USB, sans sortir la carte SD)
1. Branchez l'IC-705 en USB (Open705 démarré).
2. Ouvrez **[sebradio.github.io/Open705](https://sebradio.github.io/Open705/)** dans Chrome ou Edge.
3. Cliquez sur **Connecter IC-705 (USB)**, sélectionnez `APP.BIN` et `DSPPROG.BIN`, puis **Injecter**.

---

## Compilation depuis les sources

```sh
python3 build.py          # compile BOOT.BIN, APP.BIN et DSPPROG.BIN (WSL automatique sous Windows)
python3 build.py --test   # compile et exécute les 763 tests hôte
```

---

## Crédits & Licences

- **[Open705](https://github.com/va3bpf/Open705)** (base ARM, SHARC DSP, FPGA) — Licence **MIT** (`LICENSE`).
- **TETRA (`src/modes/tetra/`)** :
  - `libtetra`, `OpenACELP` et démodulateurs/suivi (`tetra_demod`, `tetra_burst`, `tetra_follow`) issus d'**OpenRTX** / projet C62 — Licence **GPL-3.0-or-later**.
