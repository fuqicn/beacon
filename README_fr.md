# Beacon

[English](README.md) | [简体中文](README_zh.md)

Un lanceur Minecraft multiplateforme construit avec Qt 6 Quick/QML, alimenté par le moteur
[minecraft-launcher-kernel](third_party/minecraft-launcher-kernel).

![Beacon Launcher](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/main.png)
![Page de téléchargement](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/download.png)
![Page de paramètres](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/settings.png)

## Fonctionnalités

- 🎮 **Pipeline de lancement complet Minecraft** (résolution de version, téléchargement d'actifs/bibliothèques)
- 📦 **Installation de chargeurs de mods** (Fabric, Forge, NeoForge)
- 🔐 **Authentification par compte Microsoft** (MSA)
- 🔍 **Recherche et téléchargement de mods / modpacks** avec support de Modrinth et CurseForge
- ☕ **Gestion du runtime Java** et téléchargement automatique
- 🏠 **Gestion d'instances** avec paramètres par instance
- 🎨 **Thème adapté au système** avec animations fluides
- 🔄 **Mises à jour automatiques** sur Windows / Linux / macOS
- 🌐 **Support multilingue** (chinois, anglais, japonais, français)

## Plates-formes supportées

| Plate-forme | Version minimale | Version maximale testée | Architecture | Notes |
|----------|----------------|----------------|--------------|-------|
| Windows | 10 (1809) | 11 | x86_64 (amd64), **ARM64** ✅ | Windows 7/8/8.1 **non supportés** — Qt 6 nécessite Windows 10+ |
| Linux (deb) | Debian 13 / Ubuntu 25.10 / Ubuntu 26.04 LTS | — | x86_64, ARM64 | **Seulement** Debian 13, Ubuntu 25.10 et Ubuntu 26.04 LTS (ou plus récents) livrent Qt 6.8+. Les versions plus anciennes **non supportées**. Linux Mint le plus récent **non supporté**. |
| Linux (rpm) | Fedora 40 | — | x86_64, aarch64 | Fedora 39 et en dessous **non supportés** (manquent Qt 6.8). RHEL / CentOS nécessitent une compilation manuelle. |
| Linux (arch) | Arch Linux | — | x86_64, aarch64 | Distribution rolling ; a toujours Qt 6.x |
| Linux (tar.gz) | Tout glibc ≥ 2.31 | — | x86_64, aarch64 | Fallback universel ; exécutez `./Beacon` directement |
| macOS | 12 | 27 | ARM64 (natif), x86_64 | macOS 11 et en dessous **non supportés** — Qt 6.8.3 nécessite macOS 12+ |

### Notes sur les versions Qt 6

| Distribution | Qt 6 par défaut dans les dépôts |
|--------|----------------------|
| Debian 13 (trixie) | 6.8.2 |
| Ubuntu 25.10 (kinetic) | 6.8.3 |
| Ubuntu 26.04 LTS (lunar) | 6.10.2 |
| Fedora 40 | 6.8.2 |
| Fedora 41 | 6.8.x+ |
| Arch Linux | rolling (dernier) |

## Miroirs de téléchargement

Tous les téléchargements d'actifs, de bibliothèques et de Java Minecraft passent par des miroirs définis dans
`mirrors.json` (inclus avec le lanceur) :

| Miroir | Bibliothèques / Actifs Minecraft | Modrinth | Java |
|--------|-----------------------------|----------|------|
| bmclapi | `bmclapi2.bangbang93.com` | ✅ | — |
| mcbbs | `download.mcbbs.net` | ✅ | — |
| mcimirror | `mod.mcimirror.top` | ✅ (CDN complet) | — |
| adoptium (fallback) | — | — | Binaires OpenJDK |

Le lanceur sonde tous les miroirs au démarrage et choisit le plus rapide. Vous pouvez changer
la source dans **Paramètres → Téléchargements → Source**.

## Interface utilisateur

### Écran principal
![Écran principal](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/main.png)

L'écran principal fournit un accès facile à toutes vos instances Minecraft, avec des options de lancement rapide et de gestion d'instances.

### Page de téléchargement
![Page de téléchargement](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/download.png)

Parcourez et téléchargez des mods, des modpacks, des packs de ressources et des shaders depuis Modrinth et CurseForge avec des options de filtrage avancées.

### Page de paramètres
![Page de paramètres](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/settings.png)

Personnalisez votre expérience de lanceur avec des paramètres détaillés pour Java, lancement du jeu, téléchargements et apparence.

## Fonctionnalités principales

### 1. Gestion d'instances
- Créez et gérez plusieurs instances Minecraft
- Chaque instance peut avoir ses propres paramètres, version Java et mods
- Support des différentes versions Minecraft et chargeurs de mods

### 2. Support des mods et modpacks
- Recherchez et téléchargez des mods depuis Modrinth et CurseForge
- Installez des modpacks populaires en un clic
- Résolution automatique des dépendances

### 3. Gestion Java
- Détection et téléchargement automatiques de Java
- Support des chemins Java personnalisés
- Optimisation de l'allocation mémoire basée sur les ressources système

### 4. Gestion des ressources
- Support des packs de shaders, packs de ressources et packs de données
- Installation automatique dans les bons répertoires
- Aperçu et gestion des ressources installées

### 5. Système de mises à jour
- Mises à jour automatiques avec contrôle utilisateur du timing d'installation
- Support de trois modes d'installation : immédiat, à la fermeture ou au prochain lancement
- Mécanisme de mise à jour multiplateforme

### 6. Diagnostic des plantages
- Analyse automatique des rapports de plantage
- Identification intelligente des problèmes courants (mémoire, version Java, conflits de mods)
- Accès facile aux journaux et informations de diagnostic

## Construction

### Prérequis

- Compilateur C++17 (GCC 10+, Clang 12+, MSVC 2022 17+)
- Qt 6.8+ (Core, Network, Quick, Qml, QuickControls2, QuickDialogs2, Svg, Widgets)
- CMake 3.16+
- zlib

```bash
cmake -B build -S .
cmake --build build --target Beacon
```

Ou avec le script de construction en une ligne :

```bash
python pack.py
```

Le noyau du lanceur est inclus dans `third_party/minecraft-launcher-kernel`.

### Empaquetage Linux (une commande)

```bash
# Debian / Ubuntu (arm64 sur Mac Apple Silicon également supporté)
python pack.py --build-dir build-deb

# Fedora / RHEL
podman run -v $(pwd):/workspace -w /workspace fedora:40 \
  bash -c 'dnf install -y cmake ninja rpm-build qt6-qtbase-devel && python pack.py --build-dir build-rpm'

# Arch Linux
python pack.py --build-dir build-arch
```

Paquets de sortie :

| Format | Nom de fichier | Commande d'installation |
|--------|-----------|----------------|
| Debian (.deb) | `BeaconLauncher-deb-amd64.deb` | `sudo dpkg -i BeaconLauncher-deb-amd64.deb` |
| RPM (.rpm) | `BeaconLauncher-redhat-x86_64.rpm` | `sudo dnf install BeaconLauncher-redhat-x86_64.rpm` |
| Arch (.pkg.tar.zst) | `BeaconLauncher-arch-x86_64.pkg.tar.zst` | `sudo pacman -U BeaconLauncher-arch-x86_64.pkg.tar.zst` |
| Tarball générique | `beacon-1.0.4-linux-x86_64.tar.gz` | Extrait et exécute `./Beacon` |

### Empaquetage Windows (une commande)

```powershell
# x86_64 (par défaut)
python pack.py --msvc

# ARM64 (Surface Pro X, laptops Snapdragon)
python pack.py --msvc --arch arm64 --build-dir build-arm
```

Paquets de sortie :

| Architecture | Auto-extracteur | Archive de données | Notes |
|-------------|---------------|-------------|-------|
| x86_64 | `BeaconLauncher-windows-amd64.exe` | `beacon.zip` | Fonctionne sur tous les PC Windows 10/11 |
| **ARM64** | `BeaconLauncher-windows-arm64.exe` | `beacon.zip` | Fonctionne sur Surface Pro X, laptops Snapdragon ; inclut tous les Qt + DLL runtime MSVC |

L'auto-extracteur embarque l'archive de données et l'extrait dans un répertoire d'installation persistant.
Les builds ARM64 incluent leur propre copie du runtime MSVC C++ (vcruntime, msvcp) donc
aucune installation séparée du VC Redistributable n'est nécessaire.

## Répertoires de données

| Plate-forme | Répertoire de données du lanceur |
|----------|------------------|
| Windows | `<exe>/../game/` (préservé à travers les mises à jour auto-extracteur) |
| Linux | `~/.local/share/beacon-launcher/` |
| macOS | `~/Library/Application Support/beacon-launcher/` |

Fichiers persistants : `.minecraft/`, `auth/`, `cache/`, `.runtime/`, `settings.ini`.

## Licence

Copyright (C) 2024-2026 fuqicn

Ce programme est un logiciel libre : vous pouvez le redistribuer et/ou le modifier
sous les termes de la Licence Publique Générale GNU publiée par
la Free Software Foundation, soit la version 3 de la Licence, soit
(à votre choix) toute version ultérieure.

Ce programme est distribué dans l'espoir qu'il sera utile, mais SANS AUCUNE GARANTIE ;
sans même la garantie implicite de COMMERCIALISABILITÉ ou d'ADÉQUATION À UN OBJECTIF PARTICULIER.
Voir le fichier [LICENSE](LICENSE) pour plus de détails.

Le noyau du lanceur embarqué (`third_party/minecraft-launcher-kernel`) est
sous licence MIT. Voir [NOTICE](NOTICE) et
`third_party/minecraft-launcher-kernel/LICENSE` pour plus de détails.

## Remerciements

- opencode
- deepseek
- agnes

 captures d'écran

Pour plus de captures d'écran et de démonstrations, veuillez visiter notre [dépôt GitHub](https://github.com/fuqicn/beacon).