# Plugins CyAudioLab

Un plugin ajoute un outil d’analyse ou de traitement à CyAudioLab sans modifier l’application. Les outils intégrés (`CyAudioLab::Tools`, écrits avec CyDSP) et les bibliothèques externes suivent le même contrat, défini dans [`plugin.hpp`](../include/cy_audio_lab/plugin.hpp) :

- un **descripteur** déclare l’identifiant, la version, les paramètres et les entrées de l’outil ;
- un **analyseur** (`PluginKind::analyzer`) rend des mesures, des événements, des courbes, des tableaux et des remarques. Le résultat est enregistré dans le dossier (schéma 17) puis rejoué lors de la vérification ;
- un **traitement** (`PluginKind::processor`) rend de l’audio mono de même longueur. Il sert aux aides à l’écoute (chaîne de traitements) et aux extraits traités enregistrés dans le dossier.

## Règles de reproductibilité

- Un résultat doit être **déterministe** pour les mêmes échantillons et les mêmes paramètres : pas de hasard, pas d’état global, pas de dépendance à l’heure ou au réseau.
- Le dossier enregistre l’identifiant, la version et le jeu complet de paramètres. Pour une bibliothèque externe, il enregistre aussi le SHA-256 du fichier.
- Le rejeu exige le même identifiant et la même version (et le même fichier pour un plugin externe). Sinon, le résultat est marqué **indisponible** : il n’est ni validé ni invalidé.
- Changez la version dès que l’algorithme ou ses valeurs par défaut changent.
- Les mesures sont comparées avec une tolérance relative de 10⁻⁶ par défaut. `PluginMetric::tolerance` et `PluginSeries::tolerance` fixent une tolérance absolue. `PluginResult::event_frame_tolerance` tolère un décalage des bornes d’événements.

## Descripteur

| Champ | Rôle |
| --- | --- |
| `id` | Identifiant stable : minuscules, chiffres, `.`, `_` ou `-` (par exemple `labo.vitesse_moteur`). |
| `version` | Version de l’algorithme. |
| `kind` | `analyzer` ou `processor`. |
| `label`, `category`, `summary` | Textes en anglais. Les outils intégrés sont traduits par l’interface. |
| `scope` | `selection` (plage choisie ou piste entière), `whole_track` ou `file` (structure du fichier, sans décodage). |
| `multichannel` | Reçoit tous les canaux entrelacés au lieu du canal ou du mixage choisi. |
| `uses_band`, `requires_band` | Bande de fréquences de l’onglet Sélection. |
| `uses_regions`, `requires_regions` | Régions temps-fréquence tracées sur le spectrogramme. |
| `reference`, `requires_reference`, `reference_label` | Entrée supplémentaire : `recording` (autre enregistrement, ajouté au dossier comme source) ou `noise_sample` (passage de bruit seul de la même piste). |
| `parameters` | Paramètres `number`, `integer`, `boolean` ou `choice`, avec `minimum`, `maximum`, `default`, `unit`, `help` et `choices` (`id`, `label`). |

`resolve_parameters()` complète les valeurs par défaut et refuse les identifiants inconnus, les types incorrects et les valeurs hors limites.

## Résultat d’un analyseur

| Élément | Contenu |
| --- | --- |
| `summary` | Une phrase. |
| `metrics` | `id`, `label`, `unit`, `value` et `tolerance` facultative. |
| `events` | `kind`, `label`, `frames` (trames **absolues** de la piste), `band`, `related` (par exemple le passage d’origine d’une répétition), `score`, `severity` (`info`, `notice`, `warning`) et `detail`. Les événements `notice` et `warning` apparaissent comme repères sur la frise et parmi les points d’intérêt. |
| `series` | Courbes `x`/`y` affichées en `line`, en `bars` ou en `track`. Une courbe `track` a pour abscisse des secondes de la piste et pour ordonnée des Hz. Elle se superpose au spectrogramme (hauteur de voix, formants, fréquence dominante). `NaN` marque une interruption. |
| `tables` | Colonnes et lignes de texte. |
| `notes` | Limites d’interprétation. |

La trame `request.input.first_frame` est celle du premier échantillon reçu : un événement trouvé à l’indice local `i` se situe à la trame `first_frame + i`.

## Bibliothèque externe (ABI C)

Une bibliothèque `.dll` (ou `.so`, `.dylib`) exporte `cyal_plugin_entry`, déclarée dans [`plugin_abi.h`](../include/cy_audio_lab/plugin_abi.h). Elle ne dépend que de ce fichier C et peut être écrite dans n’importe quel langage capable d’exporter des fonctions C.

```c
CYAL_PLUGIN_EXPORT const cyal_plugin* cyal_plugin_entry(uint32_t index);
```

La fonction rend un plugin par index (0, 1, …), puis `NULL`. Chaque `cyal_plugin` fournit :

- `descriptor_json` : le descripteur ci-dessus, en JSON UTF-8 ;
- `analyze(request_json, input, reference, host)` : rend un résultat JSON, ou `{"error": "message"}` ;
- `process(request_json, input, reference, output, host)` : écrit `input->frames` échantillons mono dans `output` et rend `NULL`, ou un message d’erreur ;
- `release(text)` : libère les chaînes rendues.

`request_json` contient `parameters`, `band` (`[bas, haut]` ou `null`), `regions` (`frames` et `band`), `first_frame`, `reference_first_frame`, `source_channels` et `file`. `host->cancelled(host->context)` indique une annulation et `host->progress(host->context, fraction)` publie l’avancement.

L’exemple [`examples/plugins/example_plugin.cpp`](../examples/plugins/example_plugin.cpp) expose un analyseur (taux de passage par zéro) et un traitement (gain). Le test `cy_audio_lab.plugins` le compile, l’enregistre dans un dossier, le rejoue et vérifie le SHA-256 de la bibliothèque.

```cmake
add_library(mon_plugin MODULE mon_plugin.cpp)
target_include_directories(mon_plugin PRIVATE "<CyAudioLab>/include")
set_target_properties(mon_plugin PROPERTIES PREFIX "")
```

## Installation

L’application charge au démarrage :

1. les outils intégrés ;
2. les bibliothèques du dossier `plugins` placé à côté de `CyAudioLab.exe` ;
3. les bibliothèques du dossier `plugins` des données utilisateur.

La page **Réglages** liste les plugins chargés et les erreurs de chargement, et ouvre ces dossiers. Un identifiant déjà présent est refusé.

## Plugins dans une application hôte (C++)

```cpp
cy::audio::PluginRegistry plugins;
cy::audio::tools::register_builtin_plugins(plugins);     // CyAudioLab::Tools
plugins.add(std::make_shared<MonAnalyseur>());           // classe dérivée de cy::audio::Plugin
plugins.load_directory("plugins");

auto record = cy::audio::record_case_plugin_analysis(document, directory, plugins, slice,
    {"cy.voice", {}, std::nullopt, {}, std::nullopt}, "analyse-1");
document.plugin_analyses.push_back(record);
const auto replay = cy::audio::replay_case(document, directory, nullptr, &plugins);
```

`record_case_processed_excerpt()` exécute une chaîne de traitements sur une plage et écrit un WAV mono IEEE float sous le dossier du cas. `apply_processing()` applique une chaîne en mémoire pour l’écoute, sans rien enregistrer.
