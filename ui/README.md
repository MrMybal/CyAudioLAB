# CyAudioLab UI

Module C++20 intégrable dans une application qui utilise CyAudioLab et CyUI. La cible CMake `CyAudioLab::UI` fournit des panneaux Dear ImGui que l’hôte place dans ses propres fenêtres. `CyAudioLab::Core` reste utilisable seul.

Pour l’utilisation des panneaux, consultez [le manuel bilingue](../Documentation/Documentation.html#/fr/overview), [la sélection et les mesures](../Documentation/Documentation.html#/fr/analysis/selection) et [le dépannage](../Documentation/Documentation.html#/fr/troubleshooting). Les liens ci-dessous décrivent l’intégration par l’hôte.

## Intégration CMake

Dans une application qui charge déjà les deux bibliothèques, activer `AudioViews` lors de la configuration de CyUI, puis ajouter le module. Si l’application fournit déjà Dear ImGui, définir `CYUI_IMGUI_TARGET` avant d’ajouter CyUI pour partager le contexte et le moteur de rendu.

```cmake
find_package(CyAudioLab 0.1 CONFIG REQUIRED)

set(CYUI_MODULES AudioViews)
set(CYUI_BUILD_DEMO OFF)
set(CYUI_BUILD_GALLERY OFF)
set(CYUI_BUILD_AUDIO OFF)
add_subdirectory(external/CyUI)

add_subdirectory(external/CyAudioLab/ui cy_audio_lab_ui)
target_link_libraries(mon_application PRIVATE CyAudioLab::UI)
```

On peut aussi configurer `ui/` directement avec un préfixe d’installation de CyAudioLab et un checkout de CyUI. Sous Windows, placer les DLL des SDK utilisés par Core à côté de l’exécutable.

```sh
cmake -S ui -B build/ui -DCMAKE_PREFIX_PATH=/path/to/cyaudiolab -DCYAUDIOLAB_CYUI_SOURCE_DIR=/path/to/CyUI
cmake --build build/ui --config Release
ctest --test-dir build/ui -C Release --output-on-failure
```

## Panneaux et échanges avec l’hôte

Appeler `cy::audio::ui::register_translations()` une fois au démarrage. L’hôte configure CyUI dans son contexte ImGui et choisit la langue avec `cyui::setLocale("en")` ou `cyui::setLocale("fr")`. Garder un `WorkbenchState` par instance de panneau.

```cpp
#include <cy_audio_lab_ui/workbench.hpp>

namespace audio_ui = cy::audio::ui;

audio_ui::WorkbenchState panel;

// À chaque image, dans une fenêtre ImGui de l’hôte.
void draw_audio_panel(const audio_ui::WorkbenchData& data) {
    for (auto&& request : audio_ui::draw_workbench("investigation", panel, data)) {
        dispatch_to_host(std::move(request));
    }
}
```

`draw_workbench` dessine l’espace complet dans la région de l’hôte : traitement en cours, barre de commandes, sélecteur de pages et page active. Une application dotée de sa propre navigation appelle `draw_page` avec une `Page` (`overview`, `signal`, `results`, `annotations`, `integrity`) et place `draw_command_bar` dans sa barre supérieure. `playback_request` et `analysis_request` construisent les demandes à associer aux raccourcis clavier de l’hôte. `tool_catalog` décrit chaque outil : libellé, catégorie, portée, fichiers requis.

`WorkbenchData` emprunte des instantanés stables pendant l’appel de rendu. L’hôte remplace les instantanés sur le fil d’interface, incrémente `source_revision` lors d’un changement de source ou de piste et fournit la longueur décodée exacte si elle est connue. Les panneaux indépendants `draw_signal`, `draw_source`, `draw_results` et `draw_replay` peuvent aussi s’intégrer à une navigation existante.

| Demande | Traitement par l’hôte |
|---|---|
| `FileAction` | Afficher les sélecteurs de fichiers existants, lire ou écrire le dossier, lancer le rejeu, exporter le rapport HTML ou le bilan JSON, appeler `request_stop()` sur le traitement actif, choisir un nouveau nom de dossier (`save_case_as`) ou arrêter la lecture (`stop_playback`). |
| `SelectSource`, `SelectStream` | Charger la source ou la piste désignée, puis mettre à jour l’instantané et sa révision. |
| `Seek`, `Audition` | Positionner le lecteur ou jouer la sélection. Une bande dans `Audition` permet de préparer l’écoute avec `listen_band()`. `Audition::listening` décrit les aides à l’écoute demandées : boucle, vitesse, normalisation, gain, réduction de bruit et `chain`, la chaîne de traitements à appliquer avec `apply_processing()`. Ses étapes arrivent complétées par la bande, les régions et l’échantillon de bruit de l’espace de travail. |
| `AnalysisRequest` | Capturer la source active et lancer l’outil demandé sur un fil de travail. La plage facultative décrit une sélection en trames décodées, avec fin exclue. Une plage absente sélectionne la piste entière. L’hôte fournit les entrées propres aux outils, telles qu’un second audio, une référence ENF, un manifeste joint ou le cache du modèle. La liste `WorkbenchData::tools` permet d’afficher les outils disponibles dans l’application. |
| `SaveAnnotation` | Attribuer un identifiant à une nouvelle annotation ou remplacer celle ayant déjà cet identifiant. Publier le dossier mis à jour dans le prochain instantané. |
| `DeleteAnnotation` | Retirer l’annotation désignée du dossier et publier le dossier mis à jour. |
| `ViewRequest` | Préparer, sans rien inscrire dans le dossier, un nouveau `SignalDisplay` couvrant la plage demandée. |
| `SpectrogramRequest` | Calculer `refine_spectrogram()` sur un fil de travail et publier le résultat dans `WorkbenchData::spectrogram_detail` tant que l’aperçu d’origine est actif. |
| `PlaybackSettings` | Appliquer à la lecture en cours la boucle et la vitesse de `ListeningOptions`. |
| `EditCase` | Remplacer le titre, `CaseInformation` et `ReportSettings` du dossier, sans invalider le rejeu. |
| `PluginAnalysis` | Exécuter un plugin d’analyse de `WorkbenchData::plugins` avec `record_case_plugin_analysis()`. Avec `reference_recording`, l’hôte fournit l’enregistrement choisi pour `ToolInput::plugin_reference` comme `run.reference`. |
| `ExportProcessed` | Exécuter une chaîne de traitements sur la sélection avec `record_case_processed_excerpt()` et enregistrer le WAV mono obtenu. |
| `ChooseInput` | Afficher le sélecteur du fichier complémentaire demandé ou l’effacer, puis le fournir dans `WorkbenchData::inputs`. |

Le navigateur de la page Signal utilise `WorkbenchData::overview`, une enveloppe de toute la piste que `OverviewBuilder` construit pendant un décodage sans dépasser son budget de points. Pour l’aperçu, calculer la forme d’onde, le spectre et le spectrogramme avec Core, puis appeler `prepare_signal_display()` hors du rendu. Les graphiques utilisent les mesures d’une plage et d’une sélection de canaux. Un nouvel aperçu peut couvrir une plage plus fine après un zoom ou une sélection. La forme d’onde et le spectrogramme partagent la navigation temporelle et le curseur de lecture. Le spectre logarithmique commence au premier bin positif. La taille des données de spectrogramme dépend de la plage et du pas FFT choisis par l’hôte.

Pour le zoom à l’échantillon, joindre le PCM mono de la plage avec `set_waveform_samples()`. Un hôte qui traite `SpectrogramRequest` active `WorkbenchData::refine_spectrogram_on_zoom`. Le spectrogramme interactif conserve la fenêtre FFT et resserre le pas entre fenêtres sur la zone visible.

Pour les travaux longs, utiliser `with_operation_control()` sur le fil de travail. `Progress::snapshot()` copie l’événement et son identifiant afin que l’hôte puisse transmettre le dernier état au fil d’interface. Le statut et les diagnostics du rejeu proviennent de `CaseReplayReport`, avec les empreintes attendues et observées, les valeurs comparées et la tolérance.

## Plugins

Renseignez `WorkbenchData::plugins` avec un `PluginRegistry` pour proposer les plugins d’analyse dans l’onglet **Analyser** et les traitements dans la chaîne d’écoute. Les régions tracées sur le spectrogramme (Maj+glisser) sont dans `SignalState::regions`. `draw_signal()` les dessine, rend la région qui vient d’être tracée dans `SignalInteraction::region` et superpose les courbes `TrackOverlay` d’un résultat. Les textes des plugins intégrés sont traduits par `register_translations()`. Voir le [guide des plugins](../docs/plugins.fr.md).
