# CyAudioLab autonome

Ouvrir `CyAudioLab.exe` sous Windows, puis sélectionner un audio. L’application affiche un aperçu des 30 premières secondes. L’onglet **Investigation** permet de choisir une piste, de sélectionner une plage et de lancer les mesures. Les analyses choisies sont inscrites dans le dossier. Le menu **Dossier** enregistre ou rouvre un manifeste JSON, lance le rejeu et exporte le rapport HTML ou le bilan JSON.

**Options** permet de changer la langue, le thème et la taille du texte. On y choisit aussi le second enregistrement, la référence ENF ou le manifeste C2PA joint. Une référence ENF JSON contient `cadence_seconds` et le tableau `frequencies_hz`, qui accepte `null` pour les points absents. La comparaison d’enregistrements et l’inspection des discontinuités acceptent une piste entière ou une limite depuis la trame zéro.

Le manifeste référence les fichiers originaux. Conserver leur emplacement pour les rejeux. Un enregistrement dans un autre dossier conserve les extraits et manifestes joints dans `cyaudiolab-assets/` à côté du JSON.

Ouvrir `Documentation/Documentation.html` dans l’installation pour consulter le manuel hors ligne.

### Modèle de voix de synthèse

Lorsque Core est compilé avec ONNX Runtime, **Options → Modèles** affiche la disponibilité du modèle AASIST. Le client natif de CyToolsCore consulte CyModelHub en arrière-plan avec la révision et le SHA‑256 attendus. CyModelHub est un service séparé. L’utilisateur peut importer un fichier vérifié, importer le modèle indiqué par le catalogue partagé ou télécharger le modèle dans le cache local. Le cache, les préférences et le journal se trouvent dans le dossier de données de l’application. `--data-dir CHEMIN` permet de choisir ce dossier.

### Compiler

Le projet racine propose trois cibles. `CyAudioLab::Core` est le moteur C++20. `CyAudioLab::UI` ajoute les panneaux CyUI réutilisables. `CyAudioLab` est l’exécutable SDL3 qui assemble les deux et utilise le client natif de CyToolsCore.

```powershell
cmake -S . -B build/desktop -DCYAUDIOLAB_BUILD_APP=ON `
  -DCYAUDIOLAB_CYUI_SOURCE_DIR=CHEMIN_SOURCE_CYUI `
  -DCMAKE_PREFIX_PATH="CHEMIN_SDK_CYTOOLS;CHEMIN_SDK_SDL3" `
  -DFFmpeg_ROOT=CHEMIN_SDK_FFMPEG `
  -DCYAUDIOLAB_JSON_INCLUDE_DIR=CHEMIN_INCLUDE_JSON
cmake --build build/desktop --config Release
cmake --install build/desktop --config Release --component Desktop --prefix build/desktop-install
```

Utiliser SDL3 ≥ 3.2, le SDK natif CyToolsCommunication ≥ 0.14 de CyToolsCore et une configuration CyUI compatible avec les backends SDL3 de son checkout. Dans le projet CyToolsCore, le guide `Docs/NativeCommunication.md` décrit la compilation du SDK natif et de sa dépendance CyMCPSDK. Les options Core `CYAUDIOLAB_ENABLE_ONNX` et `CYAUDIOLAB_ENABLE_C2PA` activent les outils facultatifs. Sous Windows, le build place les DLL nécessaires à côté de l’exécutable.

Dans une application existante, intégrer uniquement `CyAudioLab::Core` ou ajouter `CyAudioLab::UI` selon le [guide du module](../ui/README.md).
