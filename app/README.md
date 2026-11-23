# CyAudioLab autonome

Ouvrir `CyAudioLab.exe` sous Windows, puis ouvrir un audio depuis la **Vue d’ensemble**, avec **Ctrl+O** ou par glisser-déposer. L’application calcule le SHA-256, décode toute la piste pour tracer son navigateur et charge en détail les 30 premières secondes. La barre latérale donne accès aux pages **Vue d’ensemble**, **Signal**, **Résultats**, **Annotations** et **Intégrité**. La barre de commandes regroupe l’ouverture, l’enregistrement, la lecture, la position du curseur et le traitement en cours ; la barre d’état résume le fichier actif et l’état du dossier.

Dans la page **Signal**, le navigateur choisit la partie de la piste affichée en détail. L’inspecteur de droite règle la sélection (temps ou trames, canaux, bande), lance les outils regroupés par usage et crée les annotations. Les analyses lancées pendant un traitement attendent dans une file. La page **Résultats** affiche chaque mesure avec ses graphiques et tableaux, et **Intégrité** rejoue le dossier puis exporte le rapport HTML ou le bilan JSON. **Réglages** change la langue, le thème, la densité et la taille du texte et choisit le second enregistrement, la référence ENF ou le manifeste C2PA joint, que l’onglet **Analyser** permet aussi de choisir. La vue d’ensemble décrit le dossier (référence, enquêteur, acquisition, conclusions reprises en tête du rapport) et classe les points d’intérêt où plusieurs outils concordent. L’onglet **Sélection** propose des aides à l’écoute : boucle, vitesse, normalisation, gain et réduction de bruit, qui ne modifient jamais la pièce. Un clic droit sur le spectrogramme pose une référence de mesure, et la page **Intégrité** choisit le contenu du rapport. Une référence ENF JSON contient `cadence_seconds` et le tableau `frequencies_hz`, qui accepte `null` pour les points absents. La comparaison d’enregistrements et l’inspection des discontinuités lisent toujours depuis la trame zéro.

Le manifeste référence les fichiers originaux. Conserver leur emplacement pour les rejeux. Un enregistrement dans un autre dossier conserve les extraits et manifestes joints dans `cyaudiolab-assets/` à côté du JSON.

Ouvrir `Documentation/Documentation.html` dans l’installation pour consulter le manuel hors ligne.

### Modèle de voix de synthèse

Lorsque Core est compilé avec ONNX Runtime, **Réglages** affiche la disponibilité du modèle AASIST. Le client natif de CyToolsCore consulte CyModelHub en arrière-plan avec la révision et le SHA‑256 attendus. CyModelHub est un service séparé. L’utilisateur peut importer un fichier vérifié, importer le modèle indiqué par le catalogue partagé ou télécharger le modèle dans le cache local. Le cache, les préférences et le journal se trouvent dans le dossier de données de l’application. `--data-dir CHEMIN` permet de choisir ce dossier.

### Compiler

Le projet racine propose trois cibles. `CyAudioLab::Core` est le moteur C++20. `CyAudioLab::UI` ajoute les panneaux CyUI réutilisables. `CyAudioLab` est l’exécutable SDL3 qui assemble les deux et utilise le client natif de CyToolsCore.

```powershell
cmake -S . -B build/desktop -DCYAUDIOLAB_BUILD_APP=ON `
  -DCYAUDIOLAB_CYUI_SOURCE_DIR=CHEMIN_SOURCE_CYUI `
  -DCYAUDIOLAB_CYDSP_SOURCE_DIR=CHEMIN_SOURCE_CYDSP `
  -DCMAKE_PREFIX_PATH="CHEMIN_SDK_CYTOOLS;CHEMIN_SDK_SDL3" `
  -DFFmpeg_ROOT=CHEMIN_SDK_FFMPEG `
  -DCYAUDIOLAB_JSON_INCLUDE_DIR=CHEMIN_INCLUDE_JSON
cmake --build build/desktop --config Release
cmake --install build/desktop --config Release --component Desktop --prefix build/desktop-install
```

Utiliser SDL3 ≥ 3.2, le SDK natif CyToolsCommunication ≥ 0.14 de CyToolsCore et une configuration CyUI compatible avec les backends SDL3 de son checkout. Dans le projet CyToolsCore, le guide `Docs/NativeCommunication.md` décrit la compilation du SDK natif et de sa dépendance CyMCPSDK. L’application intègre les plugins de `CyAudioLab::Tools`, compilés avec CyDSP ≥ 0.4.6, et charge au démarrage les bibliothèques des dossiers `plugins` (à côté de l’exécutable et dans les données utilisateur, voir le [guide des plugins](../docs/plugins.fr.md)). Les options Core `CYAUDIOLAB_ENABLE_ONNX` et `CYAUDIOLAB_ENABLE_C2PA` activent les outils facultatifs. Sous Windows, le build place les DLL nécessaires à côté de l’exécutable.

Dans une application existante, intégrer uniquement `CyAudioLab::Core` ou ajouter `CyAudioLab::UI` selon le [guide du module](../ui/README.md).
