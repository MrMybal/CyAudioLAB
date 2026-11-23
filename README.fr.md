<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/fr/overview">Manuel hors ligne</a><br>
      <a href="#installation">Installation</a><br>
      <a href="https://github.com/MrMybal/CyAudioLAB/issues">Tickets</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center"></td>
    <td width="300" align="right" valign="top">
      <sub>Licence du projet</sub><br><a href="LICENSE"><strong>MIT</strong></a><br>
      <sub>Version</sub><br><a href="VERSION.fr.md"><strong>0.1.0</strong></a><br>
      <strong>EN DÉVELOPPEMENT</strong>
    </td>
  </tr>
</table>

<h1 align="center">CyAudioLab</h1>

CyAudioLab est un ensemble d’outils C++20 d’investigation audio locale. Analysez un enregistrement dans l’application autonome, intégrez ses panneaux CyUI dans un outil de bureau ou liez le moteur audio directement à votre code.

L’application autonome Windows x64 a été testée localement. Les [notes de version](VERSION.fr.md) décrivent les parcours validés et les limites actuelles.

[![CyAudioLab affiche la forme d’onde, le spectrogramme, le spectre et les commandes d’analyse](.CyDocBuild/assets/workbench.png)](.CyDocBuild/assets/workbench.png)

## Fonctions

- Examiner la forme d’onde, les pics spectraux, le spectrogramme et la densité spectrale de Welch. Sélectionner des trames, écouter une bande ou combiner des canaux.
- Examiner les discontinuités, aligner des enregistrements, lire les métadonnées BWF et les traces d’encodage MP3, extraire les statistiques LSB, les symboles DTMF ou une trace ENF.
- Vérifier la provenance C2PA et utiliser le modèle facultatif AASIST de détection de voix de synthèse. Les poids de la version épinglée se téléchargent ou s’importent séparément.
- Entourer un son sur le spectrogramme pour l’écouter seul, le retirer, le mesurer ou l’enregistrer isolé. Construire une chaîne d’écoute de filtres de restauration et d’isolation : suppression du ronflement secteur, réduction de bruit avec un échantillon de bruit, égaliseur, contrôle du niveau, réparation des clics et de l’écrêtage, outils de canaux, annulation d’une référence et séparation harmonique/percussive.
- Chercher les traces d’un encodage MP3 ou AAC antérieur, les changements du bruit de fond, les passages copiés, les échos et les écarts de spectre long terme. Mesurer l’activité vocale, la hauteur et les formants, les événements impulsionnels, la sonie et la crête vraie, les tonalités et la distorsion, le champ stéréo et la structure du fichier.
- Étendre l’application par des plugins : outils intégrés écrits avec [CyDSP](https://github.com/MrMybal/CyDSP), et bibliothèques externes via une interface C. Les résultats des plugins sont enregistrés et rejoués comme les autres analyses.
- Enregistrer les annotations et les mesures dans un dossier. Rejouer le dossier et exporter en HTML ou JSON les empreintes attendues et observées, les écarts et leurs tolérances.

---

## Installation

| Cible | Usage |
| --- | --- |
| `CyAudioLab::Core` | Moteur C++20 et paquet CMake installable |
| `CyAudioLab::UI` | Panneaux CyUI intégrables avec le moteur |
| `CyAudioLab::Tools` | Plugins d’analyse et de traitement intégrés, écrits avec CyDSP |
| `CyAudioLab` | Application autonome SDL3 qui utilise le SDK natif CyToolsCore pour la recherche de modèles |

```sh
git clone https://github.com/MrMybal/CyAudioLAB.git
cd CyAudioLAB
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Core demande CMake 3.23 ou ultérieur, un compilateur C++20, les bibliothèques de développement FFmpeg et l’en-tête nlohmann/json. Activez `CYAUDIOLAB_BUILD_UI` pour les panneaux, `CYAUDIOLAB_BUILD_TOOLS` pour les plugins intégrés ou `CYAUDIOLAB_BUILD_APP` pour la cible autonome. Les plugins demandent CyDSP : indiquez son dossier source dans `CYAUDIOLAB_CYDSP_SOURCE_DIR` ou rendez son paquet installé trouvable. L’installation de l’application inclut le manuel hors ligne. [Compilation et utilisation de l’application](app/README.md) · [Intégration CyUI](ui/README.md) · [Référence détaillée de l’API](docs/reference.fr.md) · [Guide des plugins](docs/plugins.fr.md)

---

## Licence

Le code du projet est sous [licence MIT](LICENSE). Les dépendances et les poids de modèles suivent leurs propres conditions.

| Bibliothèque et source | Conditions | Usage |
| --- | --- | --- |
| [FFmpeg](https://ffmpeg.org/) | [Conditions du SDK utilisé](https://ffmpeg.org/legal.html) | Décodage et inspection de l’encodage dans Core |
| [nlohmann/json](https://github.com/nlohmann/json) | [MIT](https://github.com/nlohmann/json/blob/develop/LICENSE.MIT) | Persistance JSON |
| [CyUI et Dear ImGui](https://github.com/MrMybal/CyUI) | [CyUI MIT](https://github.com/MrMybal/CyUI/blob/main/LICENSE), [Dear ImGui MIT](https://github.com/ocornut/imgui/blob/master/LICENSE.txt) | Panneaux facultatifs et interface de bureau |
| [SDL3](https://github.com/libsdl-org/SDL) et [CyToolsCore](https://github.com/MrMybal/CyToolsCore) | [zlib](https://github.com/libsdl-org/SDL/blob/main/LICENSE.txt), [MIT](https://github.com/MrMybal/CyToolsCore/blob/main/LICENSE) | Plateforme de bureau et client natif de recherche de modèles |
| [ONNX Runtime](https://github.com/microsoft/onnxruntime) et [c2pa-rs](https://github.com/contentauth/c2pa-rs) | [ONNX Runtime MIT](https://github.com/microsoft/onnxruntime/blob/main/LICENSE), [notices c2pa-rs](https://github.com/contentauth/c2pa-rs#license) | Inférence et vérification de provenance facultatives |
| [CyDSP](https://github.com/MrMybal/CyDSP) | [MIT](https://github.com/MrMybal/CyDSP/blob/main/LICENSE) | Plugins d’analyse et de traitement intégrés |
| [CyDoc](https://github.com/MrMybal/CyDoc) | [MIT](.CyDocBuild/vendor/CyDoc-LICENSE.txt) | Génération et lecture du manuel hors ligne |

Ouvrez [Documentation.html](Documentation/Documentation.html#/fr/overview) depuis la copie locale du dépôt pour lire le manuel bilingue. [Régénérer le manuel](.CyDocBuild/README.md)
