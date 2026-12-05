# CyAudioLab autonome

Lancer `CyAudioLab.exe` sous Windows ou `CyAudioLab` sous Linux, puis ouvrir un audio depuis la **Vue d’ensemble**, avec **Ctrl+O** ou par glisser-déposer. L’application calcule le SHA-256, décode toute la piste pour tracer son navigateur et charge en détail les 30 premières secondes. La barre latérale donne accès aux pages **Vue d’ensemble**, **Signal**, **Résultats**, **Annotations** et **Intégrité**. La barre de commandes regroupe l’ouverture, l’enregistrement, la lecture, la position du curseur et le traitement en cours ; la barre d’état résume le fichier actif et l’état du dossier.

Dans la page **Signal**, le navigateur choisit la partie de la piste affichée en détail. L’inspecteur de droite règle la sélection (temps ou trames, canaux, bande), lance les outils regroupés par usage et crée les annotations. Les analyses lancées pendant un traitement attendent dans une file. La page **Résultats** affiche chaque mesure avec ses graphiques et tableaux, et **Intégrité** rejoue le dossier puis exporte le rapport HTML ou le bilan JSON. **Réglages** change la langue, le thème, la densité et la taille du texte et choisit le second enregistrement, la référence ENF ou le manifeste C2PA joint, que l’onglet **Analyser** permet aussi de choisir. La vue d’ensemble décrit le dossier (référence, enquêteur, acquisition, conclusions reprises en tête du rapport) et classe les points d’intérêt où plusieurs outils concordent. L’onglet **Sélection** propose des aides à l’écoute : boucle, vitesse, normalisation, gain et réduction de bruit, qui ne modifient jamais la pièce. Un clic droit sur le spectrogramme pose une référence de mesure, et la page **Intégrité** choisit le contenu du rapport. Une référence ENF JSON contient `cadence_seconds` et le tableau `frequencies_hz`, qui accepte `null` pour les points absents. La comparaison d’enregistrements et l’inspection des discontinuités lisent toujours depuis la trame zéro.

Le manifeste référence les fichiers originaux. Conserver leur emplacement pour les rejeux. Un enregistrement dans un autre dossier conserve les extraits et manifestes joints dans `cyaudiolab-assets/` à côté du JSON.

Ouvrez le [manuel hors ligne](../Documentation/Documentation.html#/fr/overview), également accessible par **F1** ou **Aide → Manuel d’utilisation**. Le [premier dossier guidé](../Documentation/Documentation.html#/fr/quickstart), le [tutoriel de réduction du bruit](../Documentation/Documentation.html#/fr/tools/noise-walkthrough) et le [dépannage](../Documentation/Documentation.html#/fr/troubleshooting) complètent ce guide de compilation. Le lecteur CyDoc 0.2.0 fournit les éditions anglaise et française ; l’installation doit conserver `Documentation/Documentation.html` et son dossier `DocData/` ensemble.

### Édition portable

Extrayez le ZIP portable entier dans un dossier accessible en écriture et lancez l’exécutable. Le marqueur `_cyinstall/portable.json` sélectionne automatiquement `UserData/` à côté de l’application pour les réglages, modèles locaux, plugins et journaux. Conservez ce dossier lors d’un déplacement ; les chemins des originaux restent ceux inscrits dans les dossiers d’investigation. L’option explicite `--data-dir CHEMIN` reste prioritaire. Le moteur CyInstaller embarqué conserve aussi son état et ses mises à jour dans la copie portable, sans inscription au système. Sous Linux, les bibliothèques FFmpeg 6 restent un prérequis système.

### Modèle de voix de synthèse

Lorsque Core est compilé avec ONNX Runtime, **Réglages** affiche la disponibilité du modèle AASIST. Le client C++ de CyModelHub recherche en arrière-plan le fichier ONNX de la révision attendue et vérifie sa taille et son SHA-256. La détection et le rejeu utilisent le chemin partagé en lecture seule. **Installer le modèle partagé** demande l’installation au service ou rejoint un téléchargement en cours. **Importer un fichier modèle** reste disponible pour utiliser le cache local hors ligne.

Le client se connecte au service CyModelHub de l’utilisateur et le démarre au besoin. Pour une installation à un emplacement personnalisé, définissez `CYMODELHUB_SERVICE` avec le chemin de `CyModelHubService.exe` avant de lancer CyAudioLab. Si le service est inaccessible, **Réglages** donne accès à son [setup officiel](https://github.com/MrMybal/CyModelHub/releases/latest). Le cache local, les préférences et le journal utilisent le dossier de données sélectionné avec `--data-dir CHEMIN`.

### Compiler

Le projet racine propose trois cibles. `CyAudioLab::Core` est le moteur C++20. `CyAudioLab::UI` ajoute les panneaux CyUI réutilisables. `CyAudioLab` est l’exécutable SDL3 qui assemble les deux et lie le client C++ de CyModelHub.

La compilation de référence utilise [CyUI 1.3.0](https://github.com/MrMybal/CyUI/blob/1e9ed1f5fb6981fb54644184766c44a3cb93691e/VERSION.fr.md) au commit `1e9ed1f5fb6981fb54644184766c44a3cb93691e`. Préparez un checkout distinct si le dossier CyUI habituel est partagé.

```powershell
git clone --no-checkout https://github.com/MrMybal/CyUI.git ../CyUI-1.3.0
git -C ../CyUI-1.3.0 checkout --detach 1e9ed1f5fb6981fb54644184766c44a3cb93691e
cmake -S . -B build/desktop -DCYAUDIOLAB_BUILD_APP=ON `
  -DCYAUDIOLAB_CYUI_SOURCE_DIR=../CyUI-1.3.0 `
  -DCYAUDIOLAB_CYDSP_SOURCE_DIR=CHEMIN_SOURCE_CYDSP `
  -DCYAUDIOLAB_CYMODELHUB_SOURCE_DIR=CHEMIN_SOURCE_CYMODELHUB `
  -DCMAKE_PREFIX_PATH=CHEMIN_SDK_SDL3 `
  -DFFmpeg_ROOT=CHEMIN_SDK_FFMPEG `
  -DCYAUDIOLAB_JSON_INCLUDE_DIR=CHEMIN_INCLUDE_JSON
cmake --build build/desktop --config Release
cmake --install build/desktop --config Release --component Desktop --prefix build/desktop-install
```

Utilisez CMake ≥ 3.24 pour le build Desktop, SDL3 ≥ 3.2 et CyUI ≥ 1.3.0. Le sous-projet CyModelHub compile uniquement `CyModelHub::Client`. La révision de référence est `bda477b76f563fef6b02213fe630a87530399c9f` (0.1.2). Si vous réutilisez un build configuré avec un autre checkout CyUI, pointez aussi `CYAUDIOLAB_IMGUI_SDL_DIR` vers `third_party/imgui-sdl3` dans le checkout sélectionné. La version de CyUI utilisée apparaît dans **Aide → À propos de CyAudioLab**. L’application intègre les plugins de `CyAudioLab::Tools`, compilés avec CyDSP ≥ 0.4.6, et charge au démarrage les bibliothèques des dossiers `plugins` (à côté de l’exécutable et dans les données utilisateur, voir le [guide des plugins](../docs/plugins.fr.md)). Les options Core `CYAUDIOLAB_ENABLE_ONNX` et `CYAUDIOLAB_ENABLE_C2PA` activent les outils facultatifs. Sous Windows, le build place les DLL nécessaires à côté de l’exécutable.

Le test `cy_audio_lab.app_catalog` s’active avec ONNX Runtime, `CYAUDIOLAB_TEST_CYMODELHUB_SERVICE` et les fichiers de test `CYAUDIOLAB_TEST_SPEECH_MODEL` et `CYAUDIOLAB_TEST_SPEECH_AUDIO`. Il démarre un service dans un profil temporaire et utilise un modèle fictif pour le catalogue, puis le fichier AASIST de test pour la détection et le rejeu.

## Installateur Ubuntu 24.04 x86_64

Installez les outils de compilation et les en-têtes fournis par Ubuntu. Renseignez les chemins des sources CyUI, CyDSP et CyModelHub, et celui d’un SDK SDL3 compilé sous Linux.

```bash
sudo apt install build-essential cmake ninja-build pkg-config nlohmann-json3-dev \
  libavformat-dev libavcodec-dev libavutil-dev libswresample-dev libcurl4-openssl-dev
cmake -S . -B build/desktop -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCYAUDIOLAB_BUILD_APP=ON -DCYAUDIOLAB_CYUI_SOURCE_DIR=../CyUI-1.3.0 \
  -DCYAUDIOLAB_CYDSP_SOURCE_DIR=../CyDSP \
  -DCYAUDIOLAB_CYMODELHUB_SOURCE_DIR=../CyModelHub \
  -DCMAKE_PREFIX_PATH=/chemin/vers/sdl3
cmake --build build/desktop --parallel
ctest --test-dir build/desktop --output-on-failure
```

Construisez `cyinstall` et `cyinstall-ui` pour Linux depuis la même révision de CyInstaller et placez-les dans le même dossier. Le [manifeste commun](../.cyinstaller/cyinstaller-release.json) active explicitement `signing.mode: github`. Aucune clé ni option `--key` n’est nécessaire. Il produit `.run`, `.deb` et ZIP portable sans dépôt APT éditeur.

```bash
bash scripts/package-linux.sh build/desktop /chemin/vers/cyinstall \
  build/dist/linux
build/dist/linux/CyAudioLab-0.1.3-linux-x64-setup.run
```

Le script produit les installateurs hors ligne, les paquets, le moteur, les métadonnées GitHub et les sommes SHA-256, sans signature de release. Le paquet s’appuie sur les bibliothèques FFmpeg 6 d’Ubuntu 24.04. CyInstaller identifie `libavformat60` comme prérequis. Les données CyAudioLab se trouvent sous `${XDG_DATA_HOME:-$HOME/.local/share}/CyLabs/CyAudioLab`. Depuis une installation gérée, **Aide → Rechercher des mises à jour** ouvre la fenêtre CyInstaller.

## Installateur et mises à jour Windows

Le manifeste [CyInstaller](../.cyinstaller/cyinstaller-release.json) déclare `mrmybal.cyaudiolab` pour une installation Windows x64 par utilisateur. Les dossiers de travail, les préférences, les modèles et les plugins utilisateur restent dans `%APPDATA%\CyLabs\CyAudioLab`. Les dossiers exportés et les enregistrements d’origine restent à l’emplacement choisi dans l’application.

Dans un terminal de compilation MSVC x64, lancez depuis la racine du dépôt après avoir configuré le build Desktop. Utilisez les deux exécutables CyInstaller issus de la même compilation et placés dans le même dossier.

```powershell
.\scripts\package-windows.ps1 -BuildDir build/desktop `
    -CyInstall D:/_Project/CyInstaller/build/bin/Release/cyinstall.exe `
    -Output build/dist/cyinstaller
```

Le script installe le composant Desktop dans un dossier de préparation, puis génère l’installateur hors ligne, le paquet Windows x64, le moteur, `update.json` et les sommes SHA-256. Il reprend la version du build CMake et son entrée dans [CHANGELOG.md](../CHANGELOG.md). Pour une nouvelle version, fournissez `-Previous` avec le `update.json` précédent. Le mode GitHub ne nécessite aucune clé de signature.

Dans une installation CyInstaller, **Aide → Rechercher des mises à jour** ouvre la fenêtre du moteur. Elle permet de consulter la version, de télécharger la mise à jour puis de l’appliquer après la fermeture normale de CyAudioLab. L’application confirme son démarrage après la première image et journalise la version précédente lors d’une relance. Les recherches automatiques suivent la configuration CyInstaller.

Pour la distribution en ligne, publiez ensemble les fichiers générés dans le dépôt de distribution `MrMybal/CyAudioLAB`, avec un accès en lecture sans jeton. L’option `-WebSetup` génère aussi un installateur qui télécharge la release publiée. L’installateur hors ligne contient le paquet applicatif et demande le redistribuable Visual C++ x64 si celui-ci manque sur le poste.

Dans une application existante, intégrer uniquement `CyAudioLab::Core` ou ajouter `CyAudioLab::UI` selon le [guide du module](../ui/README.md).

## Distribution 0.1.3 et migration

Consultez [le guide bilingue de migration](../Documentation/Documentation.html#/fr/updates/migration). Les anciennes installations Ed25519 refusent une mise à jour ordinaire vers GitHub : sauvegarder, désinstaller en conservant les données, puis réinstaller le setup 0.1.3 dans le programme vide. Les fichiers de release sont désormais publics et lisibles sans authentification pour les mises à jour en ligne. Aucun jeton n’est embarqué.

Pour refaire uniquement le paquetage d’un build validé, ajoutez `-SkipBuild` au script Windows ou `--skip-build` avant les arguments du script Linux. Ces options exécutent la préparation Desktop et CyInstaller sans appeler le compilateur. La version et les binaires restent ceux du build fourni. Les assistants gardent le dossier normal `CyAudioLab`, sous le même parent par défaut, et permettent une destination personnalisée avec `install.allow_custom_dir: true`. Le `.deb` conserve son emplacement APT natif. Ne déplacez pas une installation gérée en renommant son dossier : suivez [la procédure de changement d’emplacement](../Documentation/Documentation.html#/fr/updates/location).

## MCP dans la distribution 0.1.3

Les paquets incluent CyAudioLabMCP et mcp-host.json avec Code Mode et index documentaire à la demande activés. Le client MCP stdio lance le serveur avec --config suivi du chemin de ce JSON. Les sources audio restent explicitement choisies par l’hôte. Voir [le guide MCP](../docs/mcp.fr.md). Pour compiler le Desktop, fournir également CYAUDIOLAB_CYMCP_SOURCE_DIR avec CyMCPSDK 0.8.0 ; CYMCP_BUILD_CODE_MODE=OFF conserve un build sans l’interpréteur.
