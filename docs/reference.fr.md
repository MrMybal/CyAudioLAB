# Référence API CyAudioLab

Bibliothèque **C++20** d’analyse et d’investigation audio. Elle lit les fichiers via les bibliothèques FFmpeg et fournit des structures C++ utilisables depuis une application de bureau, un outil en ligne de commande ou un service. Les analyses s’exécutent localement. Le module CyUI et l’application autonome utilisent cette API publique.

## Intégration CMake

Le projet nécessite CMake 3.23, un compilateur C++20, le SDK FFmpeg 5 ou ultérieur (`avformat`, `avcodec`, `avutil`, `swresample`) et l’en-tête `nlohmann/json.hpp`. Sous Linux et macOS, le transport HTTPS intégré utilise libcurl 7.63 ou ultérieur. Sous Windows, il utilise WinHTTP. Le moteur facultatif ONNX Runtime CPU a été vérifié avec le SDK 1.23.2.

```sh
cmake -S . -B build -DFFmpeg_ROOT=/path/to/ffmpeg-sdk
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix /path/to/install
```

Avec un SDK FFmpeg installé sur le système, `pkg-config` peut le trouver sans `FFmpeg_ROOT`. Si l’en-tête JSON est ailleurs, passer `-DCYAUDIOLAB_JSON_INCLUDE_DIR=/path/to/include`. Sous Windows, utiliser un terminal développeur x64 et placer les DLL des SDK à côté de l’exécutable consommateur. Avec ONNX, cela permet de charger le runtime du SDK utilisé à la compilation. Pour les tests, configurer `CYAUDIOLAB_FFMPEG_EXECUTABLE` avec le chemin du binaire `ffmpeg` active la matrice de codecs, qui nécessite les encodeurs listés dans [`tests/formats.cmake`](../tests/formats.cmake).

La version partagée expose une ABI C++. Compiler la bibliothèque et l’application avec un compilateur, une architecture et une bibliothèque standard compatibles. Sur Windows, utiliser également le même runtime C++.

| Option | Valeur par défaut | Effet |
|---|---|---|
| `BUILD_SHARED_LIBS` | `OFF` | Compile une bibliothèque partagée si activée. |
| `CYAUDIOLAB_BUILD_TESTS` | `ON` en projet principal | Compile et enregistre les tests CTest. |
| `CYAUDIOLAB_ENABLE_MODEL_DOWNLOADS` | `ON` | Active le transport système de `ModelStore::download()`. Un transport fourni par l’application et l’installation depuis un fichier fonctionnent dans les deux configurations. |
| `CYAUDIOLAB_ENABLE_ONNX` | `OFF` | Compile le moteur ONNX Runtime CPU. Passer `-DOnnxRuntime_ROOT=/path/to/sdk` si nécessaire. |
| `CYAUDIOLAB_ENABLE_C2PA` | `OFF` | Active le SDK officiel C2PA via son interface native `c2pa_c`. Passer `-DC2PA_ROOT=/path/to/sdk`. |

Projet consommateur après installation, avec le préfixe transmis via `CMAKE_PREFIX_PATH`.

```cmake
find_package(CyAudioLab 0.1 CONFIG REQUIRED)
target_link_libraries(mon_application PRIVATE CyAudioLab::Core)
```

La même cible `CyAudioLab::Core` est disponible avec `add_subdirectory()`.

Les applications Dear ImGui peuvent intégrer les panneaux d’investigation via la cible CMake optionnelle `CyAudioLab::UI`. [Intégration du module CyUI](../ui/README.md)

L’exécutable autonome `CyAudioLab` assemble le moteur, les panneaux CyUI, SDL3 et le client C++ de CyModelHub. Il s’active avec `CYAUDIOLAB_BUILD_APP=ON`. [Compiler et utiliser l’application](../app/README.md)

```cpp
#include <cy_audio_lab/cy_audio_lab.hpp>

using namespace cy::audio;

const auto source = register_source("enregistrement.m4a");
const auto decoded = decode(source.path);
const auto audio = decoded.audio.view();
const auto points = waveform(audio, 1200);
const auto image = spectrogram(audio);
const auto peaks = spectral_peaks(spectrum(audio), 5);
const auto suggestions = scan(audio);
```

## API publique

| En-tête | Fonctions |
|---|---|
| `audio.hpp` | Inventaire des formats de la compilation FFmpeg, métadonnées, pistes audio, décodage complet ou par blocs, rééchantillonnage. |
| `analysis.hpp` | Forme d’onde, statistiques par canal, mixage ou différence de canaux, FFT, spectrogramme, PSD de Welch, écoute filtrée, inspection des discontinuités, comparaison d’enregistrements, marqueurs d’anomalies, DTMF, extraction et comparaison d’une trace ENF. |
| `evidence.hpp` | SHA-256, vérification du fichier reçu, dossier JSON versionné, annotations, journal de traitements, rapport HTML, inspection RIFF/RF64/BW64, métadonnées BWF, profils MPEG et comparaison d’encodages MP3, statistiques LSB sur PCM et vérification C2PA. |
| `models.hpp` | Descripteur d’un modèle externe, téléchargement HTTPS, installation vérifiée, cache, exécution par adaptateur et moteur ONNX optionnel. |
| `operation.hpp` | Progression et annulation coopérative des traitements synchrones. |

La couverture dépend des démultiplexeurs et décodeurs activés dans le SDK FFmpeg utilisé. La matrice de tests couvre notamment WAV PCM et flottant, RF64, FLAC, MP2, MP3, AAC, M4A AAC et ALAC, Opus, Ogg Vorbis, AIFF, CAF, AU, WMA, AC-3, E-AC-3, WavPack, TTA, AMR, WebM, 3GP et MPEG-TS. Un fichier Matroska à deux pistes teste la sélection audio. Les entrées sont des fichiers locaux autonomes. Les playlists et les références externes au fichier sont bloquées.

L’API représente le son décodé en `float` entrelacé, à la fréquence et au nombre de canaux du flux. Les formats flottants peuvent contenir des valeurs hors de `[-1, 1]`. La conversion de PCM vers `float` peut perdre les bits les moins significatifs des échantillons entiers de haute précision. `inspect_wave_lsb()` lit les octets originaux d’un WAV PCM RIFF little-endian. Les mesures varient avec la source et les paramètres. Un marqueur signale un passage à examiner.

Les plages `FrameRange` sont exprimées en trames du flux décodé, début inclus et fin exclue. `decode_blocks()` fournit en plus le timestamp du média quand FFmpeg le connaît. Les vues du callback expirent au retour de celui-ci. Pour une longue piste, le consommateur peut traiter les blocs ou réaliser le spectrogramme par zones. La STFT utilise des fenêtres complètes, avec un remplissage par zéros si la sélection entière est plus courte que la taille FFT. La densité spectrale est exprimée en pleine échelle au carré par hertz. `listen_band()` produit une piste mono dérivée pour l’écoute.

`CaseDocument` conserve le hash du fichier, l’index du flux, la plage temporelle, la bande, le canal et les paramètres FFT associés aux annotations. `serialize_case()` et `parse_case()` réalisent la persistance JSON, `save_case()` et `load_case()` travaillent avec un manifeste sur disque et `render_html_report()` produit un rapport autonome. Les calculs lisent les fichiers sources en lecture seule.

`CaseInformation` décrit le contexte administratif de l’examen : référence du dossier, enquêteur ou expert, organisme, demandeur, date de réception, conditions d’acquisition et conclusions. `ReportSettings` choisit le contenu du rapport HTML : résultats écartés par identifiant, annotations et historique. Un résultat écarté reste dans le dossier et dans le rejeu, et le rapport indique combien de résultats il omet. Le schéma v16 conserve ces deux blocs ; un identifiant écarté inconnu ou répété est refusé. Les dossiers v1 à v15 restent lisibles.

`trace_enf()` fournit une série de fréquences candidates. `match_enf()` compare cette série à une référence fournie par l’application, à la même cadence.

### Fichiers longs, progression et annulation

`decode_blocks()` traite le fichier successivement et réutilise le tampon de bloc. Les statistiques de canaux du dossier et l’inspection des discontinuités lisent aussi le flux par blocs. `sha256()` et l’inspection LSB lisent le fichier par lots. `decode()` conserve tout le flux sélectionné en mémoire. La comparaison conserve les deux sélections, et le spectrogramme conserve les valeurs de toutes les fenêtres demandées. Pour ces analyses, limiter la plage ou le nombre de trames en fonction de la mémoire disponible.

`decode_blocks_at()` commence directement à une trame donnée lorsque cette position correspond exactement au fichier : PCM non compressé en WAV, W64 ou AIFF. Les numéros de trames des blocs, `max_frames` et `frames_decoded` sont alors absolus, comme avec `decode_blocks()`. Pour un format compressé, dont le décalage d’encodeur rendrait les positions approximatives, la fonction ne renvoie rien avant tout appel du callback, et l’appelant décode depuis le début.

Une application peut exécuter le traitement sur un fil de travail et en demander l’annulation depuis un autre fil avec `std::stop_source`. Le callback s’exécute sur le fil du traitement. Cette interface permet d’utiliser les mêmes commandes pour le décodage, le calcul des empreintes, les analyses, le transfert de modèles et le rejeu du dossier.

```cpp
std::stop_source annulation;
const cy::audio::OperationControl controle{
    annulation.get_token(),
    [](const cy::audio::OperationProgress& etat) {
        // Transmettre etat.stage, etat.completed, etat.total et etat.unit à l’interface.
    },
};

try {
    const auto bilan = cy::audio::with_operation_control(controle, [&] {
        return cy::audio::replay_case("dossier/case.json");
    });
    cy::audio::save_case_replay("dossier/replay.json", bilan);
} catch (const cy::audio::Error& erreur) {
    if (erreur.code() != cy::audio::ErrorCode::cancelled) throw;
}
```

`OperationProgress` exprime la progression locale d’une phase en octets, trames, fenêtres ou éléments. Le rejeu émet aussi les compteurs de vérification des fichiers et d’exécution des analyses. Une phase peut apparaître plusieurs fois et son total peut rester inconnu jusqu’à la fin. Copier l’identifiant `item` avant de transmettre l’événement à un autre fil. L’annulation est coopérative et prend effet aux points de contrôle du traitement ou au retour d’un appel bloquant. Un rejeu annulé lève `ErrorCode::cancelled`. Un callback de décodage qui renvoie simplement `false` termine avec `DecodeEnd::stopped`.

Le test `cy_audio_lab.large_file` génère un WAV PCM stéréo de 256 Mio et 67 108 864 trames. Il contrôle le décodage contigu par blocs, le SHA‑256, les statistiques d’une plage en fin d’enregistrement et leur rejeu après réouverture. Il exerce également l’annulation pendant le calcul du SHA‑256, le décodage, la FFT et le rejeu.

### Archives sources v0.1

Depuis la racine, après la compilation et les tests ci-dessus, CPack génère les archives ZIP et TGZ dans `build/dist`.

```sh
cpack --config build/CPackSourceConfig.cmake -B build/dist
```

Les archives incluent la licence MIT, les sources, les en-têtes, la configuration CMake et les tests. Les SDK et les poids ONNX s’obtiennent séparément selon leurs licences respectives. Le test `cy_audio_lab.installed_consumer` installe le paquet CMake, déplace son préfixe, puis compile et exécute un projet distinct avec `find_package(CyAudioLab)`. La bibliothèque et les SDK requis à l’exécution restent installables dans des emplacements séparés.

## Provenance C2PA

Avec `CYAUDIOLAB_ENABLE_C2PA=ON`, `verify_c2pa()` vérifie le manifeste intégré dans le fichier original ou le manifeste binaire `.c2pa` fourni dans `sidecar`. Le SDK valide la signature et le lien cryptographique avec l’audio. Le résultat expose la version du SDK, le manifeste actif, les informations de certificat disponibles, les codes de diagnostic et le rapport JSON. `inspect_provenance()` utilise cette vérification par défaut et accepte toujours un `ProvenanceVerifier` fourni par l’application. `c2pa_available()` indique si le moteur est compilé. [Validation C2PA](https://opensource.contentauthenticity.org/docs/manifest/reading/manifest-validation/)

```cpp
cy::audio::C2paVerificationOptions options;
options.trusted_roots_pem = racines_approuvees_pem;
const auto integre = cy::audio::verify_c2pa("enregistrement.wav", options);

options.sidecar = "enregistrement.c2pa";
const auto joint = cy::audio::verify_c2pa("enregistrement.wav", options);
```

`valid_trusted` indique un manifeste valide et une chaîne approuvée par la politique de confiance. `valid_untrusted` indique un manifeste valide dont la chaîne ne figure pas dans la politique de confiance. `invalid` indique un échec de validation, par exemple une empreinte audio différente. `missing` indique l’absence de manifeste, tandis que `unavailable` couvre les vérifications indisponibles, dont les formats non pris en charge et les compilations sans le SDK. La politique par défaut est celle du SDK. L’application peut fournir sa propre liste de racines de signataires, par exemple la liste officielle C2PA au format PEM. La vérification est locale. Les téléchargements de manifestes distants, les requêtes OCSP en direct et la résolution d’identités CAWG sont désactivés. [Paramètres du SDK](https://opensource.contentauthenticity.org/docs/manifest/json-ref/settings-schema/) · [Liste de confiance C2PA](https://github.com/c2pa-org/conformance-public/tree/main/trust-list)

La vérification utilise le SDK C2PA 0.92.2 dans les tests Windows x64. Décompresser l’archive du SDK et passer `C2PA_ROOT` avec ses répertoires `include` et `lib`. Sur Windows, placer `c2pa_c.dll` dans le répertoire de l’exécutable ou sur son chemin d’exécution. `cy_audio_lab.c2pa` signe des WAV de test avec un certificat temporaire. Il est activé si CMake trouve `c2patool` et `openssl`, dont les chemins peuvent être transmis via `CYAUDIOLAB_C2PATOOL_EXECUTABLE` et `CYAUDIOLAB_OPENSSL_EXECUTABLE`. Les formats audio de l’adaptateur incluent WAV, FLAC, MP3 et M4A. [SDK officiel](https://github.com/contentauth/c2pa-rs/releases/tag/c2pa-v0.92.2) · [Formats du SDK](https://opensource.contentauthenticity.org/docs/sdk-repos/c2pa-cpp/docs/supported-formats/)

## Rapport reproductible

```cpp
cy::audio::CaseDocument dossier;
dossier.title = "Analyse d’un enregistrement";
auto source = cy::audio::register_source(case_dir / "original.wav");
source.path = "original.wav";
dossier.sources.push_back(source);

const cy::audio::AnalysisSlice tranche{source.sha256, 0, {2400, 14400}, {}};
dossier.excerpts.push_back(cy::audio::export_case_excerpt(dossier, case_dir, tranche,
    "extrait-1", "extraits/segment.wav"));
dossier.analyses.push_back(cy::audio::record_case_analysis(dossier, case_dir, tranche,
    "niveau-1", cy::audio::StatsSettings{0.98}, "extrait-1"));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto rouvert = cy::audio::load_case(case_dir / "case.json");
const auto reprise = cy::audio::replay_case_analysis(rouvert, case_dir, "niveau-1", cy::audio::ReplayInput::excerpt);
```

Les mesures rejouables incluent les statistiques de signal, la forme d’onde, le spectre, la densité spectrale de puissance de Welch, les pics spectraux, le spectrogramme et le repérage d’anomalies. Le manifeste associe chaque mesure à la source, à l’index de piste, au canal et à sa plage de trames `[début, fin)`. Il enregistre la révision de l’analyseur, les versions de CyAudioLab et de FFmpeg, tous les paramètres utilisés et le résultat numérique. Les marqueurs rejoués restent localisés sur la chronologie de la source. Le rapport HTML affiche la recette, les résultats et les empreintes des extraits. Les valeurs individuelles des bandes du spectre et du spectrogramme figurent dans le manifeste JSON.

Chaque extrait exporté est un WAV mono float32 à la fréquence de la piste. Le manifeste conserve sa taille et son SHA‑256. Les chemins relatifs sont résolus à partir du répertoire du manifeste. Au rejeu, `ReplayInput::source` vérifie le SHA‑256 de l’original et `ReplayInput::excerpt` vérifie celui de l’extrait associé. Un fichier altéré ou une révision d’analyseur indisponible déclenche une erreur. `executed_with` donne les versions réellement utilisées au rejeu. `matches_recorded` compare les résultats numériques avec une tolérance absolue de `1e-12` et une tolérance relative de `1e-9` pour les flottants. Les positions en trames sont comparées exactement. Le schéma v2 stocke les données de rejeu et les anciens manifestes v1 restent lisibles.

Le test `cy_audio_lab.reproduction` enregistre le dossier dans un processus, puis le rouvre depuis une copie à un autre emplacement, dans un second processus. Il vérifie le rejeu depuis les deux entrées et les erreurs provoquées par une altération de même taille ou une révision indisponible.

### Rejeu complet du dossier

`replay_case()` ouvre le manifeste et vérifie les SHA‑256 des sources, des extraits WAV et des manifestes C2PA joints. Il relance les analyses, les dérivations WAV et les vérifications enregistrées. Les analyses compatibles utilisent un extrait vérifié en secours lorsque la source est absente ou altérée. Les opérations indépendantes continuent après un échec.

```cpp
const auto dossier_rejeu = cy::audio::load_case(case_dir / "case.json");
const auto resultat = cy::audio::replay_case(dossier_rejeu, case_dir);
const auto html_rejeu = cy::audio::render_html_report(dossier_rejeu, resultat);
std::ofstream(case_dir / "report.html", std::ios::binary) << html_rejeu;
```

La surcharge `render_html_report(dossier_rejeu, resultat)` affiche le bilan en tête du rapport. Le tableau des fichiers donne leur statut et les SHA‑256 attendus et observés. Le tableau des analyses indique l’entrée utilisée, le statut et les diagnostics du rejeu. Le bilan distingue un résultat différent, une entrée bloquée, un analyseur indisponible et une erreur d’exécution. `matches_recorded` vaut `true` lorsque tous les fichiers sont vérifiés et tous les résultats reproduits.

Sous chaque analyse divergente, le tableau des écarts affiche le champ, sa valeur enregistrée, sa valeur recalculée et la tolérance appliquée. Les valeurs des collections sont repérées par leur indice à partir de zéro. Les écarts de structure indiquent les tailles ou la présence des champs facultatifs. La tolérance affichée est l’écart absolu maximal accepté pour les deux valeurs comparées. Elle vaut généralement `1e-12 + 1e-9 * max(abs(enregistrée), abs(recalculée))` et vaut `1e-5` pour les scores de voix de synthèse. Les comparaisons strictes sont indiquées par « Exact ». Les mêmes écarts sont accessibles dans `CaseAnalysisReplay::differences`.

`replay_case(case_dir / "case.json")` accepte aussi directement le chemin du manifeste. Pour la détection de voix de synthèse, fournir un `ModelStore` ayant accès au modèle enregistré. `ModelStore::with_read_only_model()` permet d’utiliser un fichier partagé après vérification de sa taille et de son SHA-256.

#### Export JSON du bilan

```cpp
cy::audio::save_case_replay(case_dir / "replay.json", resultat);

const auto dossier_rouvert = cy::audio::load_case(case_dir / "case.json");
const auto bilan_rouvert = cy::audio::load_case_replay(case_dir / "replay.json");
const auto html_archive = cy::audio::render_html_report(dossier_rouvert, bilan_rouvert);
```

Le format `cy_audio_lab.case_replay` version 1 conserve le résultat global, les statuts et diagnostics par fichier et par analyse, les SHA‑256 attendus et observés, ainsi que les deux valeurs et la tolérance de chaque écart. `actual_sha256` vaut `null` quand aucune empreinte n’a pu être observée. `tolerance` vaut `null` pour une comparaison exacte. Les valeurs d’écart sont conservées sous leur représentation textuelle, avec `bytes_hex` pour les chaînes contenant des octets non UTF‑8. `serialize_case_replay()` et `parse_case_replay()` donnent accès au même format en mémoire.

Le test `cy_audio_lab.full_reproduction` relit le bilan intact après déplacement du dossier et compare sa version JSON à un nouveau rejeu. Il exporte ensuite le bilan d’un dossier modifié et vérifie la restauration des empreintes, des statuts, d’un RMS hors tolérance et d’un compteur d’écrêtage différent. Après remise en place des fichiers, la relecture du bilan sauvegardé retrouve les diagnostics du rejeu d’origine.

### Journal des traitements

L’application ajoute ses entrées `AnalysisLogEntry` à `CaseDocument::history`. Le manifeste JSON et le rapport HTML conservent leur ordre d’ajout, l’horodatage UTC, l’opération, le SHA‑256 de la source et les paramètres sous forme de paires clé-valeur. Une opération qui concerne le dossier entier peut porter une empreinte source vide.

```cpp
dossier.history.push_back({
    .timestamp_utc = "2026-11-22T14:33:12Z",
    .source_sha256 = tranche.source_sha256,
    .operation = "Spectrogramme",
    .parameters = {{"window_size", "1024"}, {"hop_size", "256"}, {"window", "hann"}},
});
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_journal = cy::audio::load_case(case_dir / "case.json");
const auto& journal = dossier_journal.history;
const auto html_journal = cy::audio::render_html_report(dossier_journal);
```

Le test `cy_audio_lab.history_restoration` rouvre une copie déplacée du dossier dans un second processus. Il compare tous les champs et leur affichage, avec deux sources, des horodatages identiques et des paramètres multilignes en UTF‑8.

### Annotations manuelles

Chaque `Annotation` associe un libellé et une note à une source, un flux et un canal. Le manifeste JSON conserve la plage `[début, fin)` en trames source, la bande de fréquences facultative et le contexte FFT lorsqu’il est fourni. Des bornes de trames identiques définissent un point. Le rapport HTML affiche le texte, le mode de canal et ses index applicables, ainsi que la position ou la plage et les bornes en Hz.

```cpp
dossier.annotations.push_back({
    .id = "passage-1",
    .source_sha256 = tranche.source_sha256,
    .stream_index = tranche.stream_index,
    .frames = tranche.frames,
    .band = cy::audio::FrequencyBand{500, 1800},
    .channel = {cy::audio::ChannelMode::single, 0},
    .label = "Passage à écouter",
    .note = "Vérifier le début du souffle.",
    .fourier = {},
});
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_annote = cy::audio::load_case(case_dir / "case.json");
const auto& annotations = dossier_annote.annotations;
const auto html = cy::audio::render_html_report(dossier_annote);
```

Le test `cy_audio_lab.annotation_restoration` rouvre une copie déplacée du dossier dans un second processus et vérifie les champs restaurés et leur affichage. Il couvre les annotations ponctuelles et les plages, les trois modes de canal et les notes multilignes en UTF‑8.

### Repérage d’anomalies rejouable

`record_case_analysis()` avec `ScanOptions` enregistre les seuils, les durées minimales et la durée de la fenêtre d’analyse. Le manifeste JSON et le rapport HTML conservent le type de chaque marqueur, sa plage `[début, fin)` en trames source, sa mesure et sa bande de fréquences lorsqu’elle est disponible. Le rapport HTML affiche les unités selon le type de marqueur.

```cpp
cy::audio::ScanOptions seuils;
seuils.silence_dbfs = -60;
seuils.full_scale_threshold = 0.98;
seuils.level_jump_db = 18;
dossier.analyses.push_back(cy::audio::record_case_analysis(
    dossier, case_dir, tranche, "anomalies-1", seuils, "extrait-1"));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_anomalies = cy::audio::load_case(case_dir / "case.json");
const auto reprise_anomalies = cy::audio::replay_case_analysis(
    dossier_anomalies, case_dir, "anomalies-1", cy::audio::ReplayInput::excerpt);
const auto& marqueurs = std::get<std::vector<cy::audio::Finding>>(reprise_anomalies.measurements);
```

Le test `cy_audio_lab.anomaly_reproduction` rouvre une copie déplacée du dossier dans un second processus. Il vérifie les cinq types de marqueurs depuis l’original et l’extrait vérifiés, puis rejoue une sélection sans anomalie.

### Mixage et différence de canaux rejouables

`export_case_excerpt()` produit un WAV mono float32 selon le mode de `AnalysisSlice::channel`. Le mode `average` fait la moyenne de tous les canaux décodés. Le mode `difference` soustrait `other_channel` de `channel`, avec des index à partir de 0. Le manifeste conserve le mode, les index, la plage `[début, fin)` en trames source et le SHA‑256 du WAV complet. Les nouveaux exports enregistrent aussi le nombre de canaux décodés et les versions utilisées. Le rapport HTML affiche ces informations et les anciens manifestes restent lisibles.

```cpp
auto mixage = tranche;
mixage.channel = {cy::audio::ChannelMode::average};
auto difference = tranche;
difference.channel = {cy::audio::ChannelMode::difference, 1, 0};

dossier.excerpts.push_back(cy::audio::export_case_excerpt(
    dossier, case_dir, mixage, "mixage-1", "extraits/mixage.wav"));
dossier.excerpts.push_back(cy::audio::export_case_excerpt(
    dossier, case_dir, difference, "difference-1", "extraits/difference.wav"));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_canaux = cy::audio::load_case(case_dir / "case.json");
const auto reprise_mixage = cy::audio::replay_case_excerpt(dossier_canaux, case_dir, "mixage-1");
const auto reprise_difference = cy::audio::replay_case_excerpt(dossier_canaux, case_dir, "difference-1");
```

`replay_case_excerpt()` relit la source vérifiée et renvoie l’audio recalculé, son empreinte WAV et le résultat de la comparaison. `verify_case_excerpt()` contrôle le WAV archivé. Le test `cy_audio_lab.channel_excerpt_reproduction` rouvre une copie déplacée du dossier dans un second processus et compare les échantillons et les empreintes pour les deux modes.

### Statistiques par canal rejouables

`record_case_channel_stats()` mesure séparément tous les canaux du flux décodé sur la plage `[début, fin)` en trames source. Le manifeste JSON v15 et le rapport HTML conservent cette plage, le seuil d’écrêtage et les mesures par canal dans l’ordre du décodage, à partir de l’index 0. La crête, le RMS et la composante continue signée sont exprimés en pleine échelle linéaire. `full_scale_samples` compte les échantillons dont la valeur absolue atteint ou dépasse le seuil enregistré. Les dossiers v1 à v14 restent lisibles.

```cpp
dossier.channel_stats.push_back(cy::audio::record_case_channel_stats(
    dossier, case_dir, tranche.source_sha256, tranche.stream_index,
    tranche.frames, "niveaux-canaux-1", cy::audio::StatsSettings{0.98}));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_niveaux = cy::audio::load_case(case_dir / "case.json");
const auto reprise_niveaux = cy::audio::replay_case_channel_stats(dossier_niveaux, case_dir, "niveaux-canaux-1");
const auto& mesures_par_canal = reprise_niveaux.channels;
```

Le rejeu lit le flux original après vérification de son SHA‑256 afin de retrouver tous ses canaux. Le test `cy_audio_lab.channel_stats_reproduction` rouvre une copie déplacée dans un second processus et compare les mesures de deux canaux aux valeurs attendues. Il couvre aussi une sélection d’une seule trame et une altération du fichier source.

### Écoute filtrée rejouable

`record_case_filtered_excerpt()` applique `listen_band()` à la sélection et exporte un WAV mono float32. Le manifeste JSON v14 conserve la bande en Hz, la plage `[début, fin)` en trames du flux source, le canal, les versions utilisées, le chemin relatif et le SHA‑256 du WAV complet. Le rapport HTML affiche ces données et propose un lecteur et un lien WAV lorsqu’il est enregistré à côté du manifeste. Les dossiers v1 à v13 restent lisibles.

```cpp
dossier.filtered_excerpts.push_back(cy::audio::record_case_filtered_excerpt(
    dossier, case_dir, tranche, "ecoute-1", {850, 1600}, "extraits/ecoute-1.wav", "extrait-1"));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_ecoute = cy::audio::load_case(case_dir / "case.json");
const auto reprise_ecoute = cy::audio::replay_case_filtered_excerpt(
    dossier_ecoute, case_dir, "ecoute-1", cy::audio::ReplayInput::excerpt);
const auto& audio_filtre = reprise_ecoute.audio;
const bool empreinte_identique = reprise_ecoute.matches_recorded;
```

`verify_case_filtered_excerpt()` contrôle le WAV archivé. Le rejeu recalcule l’audio depuis l’original ou l’extrait non filtré associé, après vérification de l’entrée. Il calcule en mémoire le SHA‑256 du WAV régénéré et compare les empreintes exactement. Le test `cy_audio_lab.filtered_excerpt_reproduction` rouvre une copie déplacée dans un second processus, vérifie les deux entrées et détecte une altération du WAV archivé.

### Densité spectrale de puissance de Welch rejouable

`FourierOptions` avec `SpectralScale::power_density` sélectionne la DSP de Welch. Le calcul moyenne les spectres de puissance des fenêtres complètes espacées du pas FFT. Une sélection plus courte que la taille FFT utilise une seule fenêtre complétée par des zéros. Le manifeste JSON et le rapport HTML conservent la taille de la FFT, le pas en trames, la fenêtre, l’échelle, `bin_width_hz` et toutes les valeurs dans `bins`. La bande d’indice `k` est centrée à `k * bin_width_hz`, de 0 Hz à Nyquist. Les valeurs sont exprimées en pleine échelle au carré par hertz.

```cpp
const cy::audio::FourierOptions welch{
    1024, 512, cy::audio::Window::hann, cy::audio::SpectralScale::power_density};
dossier.analyses.push_back(cy::audio::record_case_analysis(
    dossier, case_dir, tranche, "welch-1", welch, "extrait-1"));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_welch = cy::audio::load_case(case_dir / "case.json");
const auto reprise_welch = cy::audio::replay_case_analysis(
    dossier_welch, case_dir, "welch-1", cy::audio::ReplayInput::excerpt);
const auto& dsp = std::get<cy::audio::Spectrum>(reprise_welch.measurements);
```

Le test `cy_audio_lab.welch_reproduction` rouvre une copie déplacée du dossier dans un second processus. Il compare toutes les bandes depuis l’original et l’extrait vérifiés et contrôle la densité à 2 kHz et la puissance intégrée sur quatre fenêtres chevauchantes.

### Pics spectraux rejouables

`SpectralPeaksSettings` fixe la taille de la FFT, le pas, la fenêtre, l’échelle, la bande de recherche et le nombre maximal de pics. Sans bande explicite, la recherche couvre de 0 Hz à la fréquence de Nyquist. Le manifeste JSON v13 et le rapport HTML conservent ces paramètres, la bande utilisée et chaque pic avec sa fréquence en hertz et son niveau linéaire. Les pics sont classés par niveau décroissant. L’échelle `amplitude` exprime l’amplitude crête en pleine échelle. L’échelle `power_density` exprime la densité spectrale en pleine échelle au carré par hertz. Les dossiers v1 à v12 restent lisibles.

```cpp
const cy::audio::SpectralPeaksSettings params_pics{
    {1024, 256, cy::audio::Window::hann, cy::audio::SpectralScale::amplitude},
    cy::audio::FrequencyBand{450, 1100}, 5};
dossier.analyses.push_back(cy::audio::record_case_analysis(
    dossier, case_dir, tranche, "pics-1", params_pics, "extrait-1"));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_pics = cy::audio::load_case(case_dir / "case.json");
const auto reprise_pics = cy::audio::replay_case_analysis(
    dossier_pics, case_dir, "pics-1", cy::audio::ReplayInput::excerpt);
const auto& pics = std::get<cy::audio::SpectralPeaksReport>(reprise_pics.measurements).peaks;
```

Le rejeu recalcule le spectre puis détecte les pics avec la bande et la limite enregistrées. Le test `cy_audio_lab.spectral_peaks_reproduction` rouvre une copie déplacée du dossier dans un second processus. Il compare les fréquences et les niveaux depuis l’original et depuis l’extrait vérifié.

### Forme d’onde rejouable

`WaveformSettings::max_points` fixe le nombre maximal de blocs. Le JSON v12 et le rapport HTML conservent cette résolution et, pour chaque bloc, la plage `[début, fin)` en trames de la source, le minimum, le maximum et le RMS. Le dernier bloc peut être plus court et chaque bloc couvre au moins une trame. Les dossiers v1 à v11 restent lisibles.

```cpp
dossier.analyses.push_back(cy::audio::record_case_analysis(
    dossier, case_dir, tranche, "forme-onde-1", cy::audio::WaveformSettings{1200}, "extrait-1"));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_onde = cy::audio::load_case(case_dir / "case.json");
const auto reprise_onde = cy::audio::replay_case_analysis(
    dossier_onde, case_dir, "forme-onde-1", cy::audio::ReplayInput::excerpt);
const auto& blocs = std::get<std::vector<cy::audio::WaveformPoint>>(reprise_onde.measurements);
```

Le rejeu applique `waveform()` à l’original ou à l’extrait après vérification de son SHA‑256. Le test `cy_audio_lab.waveform_reproduction` rouvre une copie déplacée du dossier dans un second processus. Il compare les plages et les mesures des blocs sur les deux entrées et couvre aussi les blocs d’une seule trame.

### Spectrogramme rejouable

`SpectrogramSettings` sélectionne le spectrogramme dans `record_case_analysis()`. Le schéma JSON v11 conserve la taille de la FFT, le pas, la fenêtre, l’échelle et le début de chaque fenêtre en trames de la source. Les valeurs sont rangées par fenêtre puis par bande, avec `bins_per_frame` valeurs par fenêtre. La fréquence de la bande d’indice `k` vaut `k * bin_width_hz`. Le rapport HTML affiche les paramètres et les dimensions de la matrice. Les dossiers v1 à v10 restent lisibles.

```cpp
const cy::audio::SpectrogramSettings stft{
    {1024, 256, cy::audio::Window::hann, cy::audio::SpectralScale::power_density}};
dossier.analyses.push_back(cy::audio::record_case_analysis(
    dossier, case_dir, tranche, "spectrogramme-1", stft, "extrait-1"));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_stft = cy::audio::load_case(case_dir / "case.json");
const auto reprise_stft = cy::audio::replay_case_analysis(
    dossier_stft, case_dir, "spectrogramme-1", cy::audio::ReplayInput::excerpt);
const auto& matrice = std::get<cy::audio::Spectrogram>(reprise_stft.measurements);
```

Le rejeu utilise le même calcul STFT que `spectrogram()` sur l’original ou l’extrait vérifié. Le test `cy_audio_lab.spectrogram_reproduction` rouvre une copie déplacée du dossier dans un second processus et compare toutes les valeurs et positions sur les deux entrées. Il couvre aussi une sélection plus courte que la fenêtre FFT.

### Détection DTMF rejouable

`record_case_dtmf()` conserve la piste, le canal, la plage analysée et les paramètres de détection. Le dossier JSON v10 et le rapport HTML indiquent la taille effective de la fenêtre en trames, les seuils, chaque symbole détecté, sa plage `[début, fin)` en trames de la source et la fraction minimale d’énergie de la paire pendant l’événement. Par défaut, le détecteur utilise des fenêtres de 20 ms et exige deux fenêtres consécutives détectant le même symbole.

```cpp
cy::audio::DtmfOptions options_dtmf;
options_dtmf.minimum_consecutive_windows = 3;
dossier.dtmf_analyses.push_back(cy::audio::record_case_dtmf(
    dossier, case_dir, tranche_dtmf, "dtmf-1", options_dtmf));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_dtmf = cy::audio::load_case(case_dir / "case.json");
const auto reprise_dtmf = cy::audio::replay_case_dtmf(dossier_dtmf, case_dir, "dtmf-1");
```

Le rejeu vérifie le SHA‑256 de la source et applique les paramètres enregistrés. `matches_recorded` compare exactement les symboles et les positions en trames, et applique les tolérances numériques du rapport aux fractions d’énergie. Les dossiers v1 à v9 restent lisibles.

Le test `cy_audio_lab.dtmf_reproduction` rouvre une copie déplacée du dossier dans un second processus et retrouve la séquence `55#A` sur le canal droit, avec des positions connues. Il vérifie aussi le canal silencieux, l’effet de la durée minimale et le rejet d’un fichier modifié.

### Analyse ENF rejouable

`record_case_enf()` enregistre la piste, la plage et le canal, les paramètres d’extraction ENF et le nombre minimal de paires. Le schéma JSON v9 conserve le centre de chaque fenêtre en trames de la source, la fréquence estimée, sa proéminence et le résultat de la comparaison. La série de référence est incluse dans le dossier avec sa cadence et ses valeurs manquantes. Le rapport HTML affiche la trace, le décalage en points de référence, le nombre de paires et la corrélation, ou un résultat non concluant.

```cpp
cy::audio::CaseEnfOptions options_enf;
options_enf.trace.hop_seconds = 1;
const cy::audio::EnfReference reference_enf{1, frequences_reference};
dossier.enf_analyses.push_back(cy::audio::record_case_enf(
    dossier, case_dir, tranche_enf, "enf-1", reference_enf, options_enf));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_enf = cy::audio::load_case(case_dir / "case.json");
const auto reprise_enf = cy::audio::replay_case_enf(dossier_enf, case_dir, "enf-1");
```

La référence est une série de fréquences en hertz dont les lacunes sont représentées par `std::nullopt`. Sa cadence doit correspondre à la durée effective du pas de la trace, calculée à partir du nombre entier de trames et de la fréquence d’échantillonnage. Au rejeu, la bibliothèque vérifie le SHA‑256 de l’audio et reprend la référence du dossier. `matches_recorded` compare exactement les positions et les nombres de points, et applique les tolérances numériques du rapport aux fréquences, aux proéminences et à la corrélation. Les dossiers v1 à v8 restent lisibles.

Le test `cy_audio_lab.enf_reproduction` rouvre un dossier déplacé dans un second processus. Il retrouve un décalage connu sur une trace ENF synthétique avec des points manquants, vérifie un résultat non concluant et contrôle le rejet d’un audio modifié.

### Inspection LSB rejouable

`record_case_lsb_inspection()` enregistre la plage effective `[début, fin)` et la profondeur PCM utile lue dans l’en-tête WAV. Le dossier JSON v8 et le rapport HTML conservent les comptes de bits 0 et 1, les transitions entre échantillons et le χ² d’équilibre pour chaque canal. Les indices de canaux commencent à zéro. Ces mesures aident à repérer des distributions de bits atypiques.

```cpp
dossier.lsb_inspections.push_back(cy::audio::record_case_lsb_inspection(
    dossier, case_dir, source.sha256, "lsb-1", cy::audio::FrameRange{2400, 14400}));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_lsb = cy::audio::load_case(case_dir / "case.json");
const auto reprise_lsb = cy::audio::replay_case_lsb_inspection(dossier_lsb, case_dir, "lsb-1");
```

Le rejeu vérifie le SHA‑256 du fichier original et relit les octets PCM de la plage enregistrée. `matches_recorded` compare la plage, la profondeur et les compteurs exactement, et le χ² avec les tolérances numériques du rapport. Si l’appel initial omet la plage, le dossier conserve les limites du fichier entier. Les dossiers v1 à v7 restent lisibles.

Le test `cy_audio_lab.lsb_reproduction` rouvre une copie déplacée du dossier dans un second processus. Il vérifie les statistiques connues sur les deux canaux d’un WAV 24 bits stocké sur 32 bits, puis contrôle le rejet d’une modification d’un seul bit PCM.

### Inspection du conteneur et de l’encodage rejouable

Le schéma v7 conserve la structure RIFF, RF64 ou BW64 et les champs lus dans chaque bloc `bext`. Les octets des champs texte hors UTF‑8 sont conservés en hexadécimal. Pour un MP3, le dossier et le rapport HTML conservent le profil des trames, leur SHA‑256, la coupure spectrale et son atténuation, ainsi que les diagnostics disponibles. Une comparaison MP3 ajoute les deux profils, les taux de couverture et la relation entre les encodages.

```cpp
dossier.encoding_inspections.push_back(cy::audio::record_case_wave_inspection(
    dossier, case_dir, wav_bwf.sha256, "bwf-1"));
dossier.encoding_inspections.push_back(cy::audio::record_case_mp3_inspection(
    dossier, case_dir, mp3_examine.sha256, "mp3-1"));
dossier.encoding_inspections.push_back(cy::audio::record_case_mp3_comparison(
    dossier, case_dir, mp3_reference.sha256, mp3_examine.sha256, "mp3-avant-apres"));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_encodage = cy::audio::load_case(case_dir / "case.json");
const auto reprise_mp3 = cy::audio::replay_case_encoding_inspection(
    dossier_encodage, case_dir, "mp3-avant-apres");
```

Le rejeu contrôle le SHA‑256 du fichier examiné et celui de la référence si elle est fournie. Il relance l’analyse d’origine et compare les résultats au dossier. Les métadonnées BWF et les profils MPEG sont comparés exactement, tandis que la coupure, l’atténuation et les taux de couverture utilisent les tolérances numériques du rapport. Les dossiers v1 à v6 restent lisibles.

### Comparaison d’enregistrements rejouable

Après avoir enregistré les deux sources dans le dossier, `record_case_comparison()` compare la référence et la copie dans cet ordre. Le schéma v6 conserve les deux SHA‑256, les paramètres de comparaison et de décodage, le décalage initial, les plages alignées, les corrélations et les passages manquants, ajoutés ou répétés. Chaque plage est exprimée en trames natives du fichier auquel elle se rapporte, à sa propre fréquence d’échantillonnage. Ces données figurent aussi dans le rapport HTML.

```cpp
cy::audio::ComparisonOptions options_comparaison;
options_comparaison.minimum_correlation = 0.91;
dossier.comparisons.push_back(cy::audio::record_case_comparison(
    dossier, case_dir, reference.sha256, copie.sha256, "comparaison-1", options_comparaison));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_comparaison = cy::audio::load_case(case_dir / "case.json");
const auto reprise_comparaison = cy::audio::replay_case_comparison(
    dossier_comparaison, case_dir, "comparaison-1");
```

Le rejeu vérifie les deux fichiers puis reprend les pistes et les paramètres enregistrés. `matches_recorded` compare exactement les positions en trames et les types d’écart. Le décalage en secondes et les corrélations utilisent les mêmes tolérances numériques que les autres analyses de signal reproductibles. Les dossiers v1 à v5 restent lisibles.

### Inspection des discontinuités rejouable

`record_case_discontinuities()` inspecte la piste dans le conteneur original. Le schéma v5 conserve les seuils, la taille de fenêtre, l’index de la piste, la limite de décodage et les versions de l’analyseur et de FFmpeg. Le manifeste JSON et le rapport HTML exposent les positions en trames, la plage de contexte, les temps média attendu et observé, leur écart et les mesures du signal avant et après chaque rupture.

```cpp
cy::audio::DiscontinuityOptions discontinuities;
discontinuities.timestamp_tolerance_seconds = 0.018;
dossier.discontinuity_inspections.push_back(cy::audio::record_case_discontinuities(
    dossier, case_dir, source.sha256, "discontinuites-1", discontinuities));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_discontinuites = cy::audio::load_case(case_dir / "case.json");
const auto reprise_discontinuites = cy::audio::replay_case_discontinuities(
    dossier_discontinuites, case_dir, "discontinuites-1");
```

Le rejeu vérifie le SHA‑256 du conteneur original et réutilise la piste et les réglages enregistrés. `matches_recorded` compare exactement les positions en trames, la nature des indices et les compteurs de blocs. Les mesures numériques utilisent les mêmes tolérances que les autres analyses de signal reproductibles. Les dossiers v1 à v4 restent lisibles.

### Vérification C2PA rejouable

Avec le SDK activé, `record_case_c2pa()` vérifie l’original enregistré et renvoie une entrée à ajouter au dossier. Pour un manifeste joint, placer le fichier binaire `.c2pa` dans le dossier et renseigner son chemin relatif dans `options.sidecar`. Pour un manifeste intégré, laisser ce champ vide.

```cpp
cy::audio::C2paVerificationOptions options;
options.sidecar = "manifestes/original.c2pa";
options.trusted_roots_pem = racines_approuvees_pem;
dossier.c2pa_verifications.push_back(cy::audio::record_case_c2pa(
    dossier, case_dir, source.sha256, "provenance-1", options));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_c2pa = cy::audio::load_case(case_dir / "case.json");
const auto reprise_c2pa = cy::audio::replay_case_c2pa(dossier_c2pa, case_dir, "provenance-1");
```

Le schéma v3 conserve le statut, le signataire, la version du SDK, les racines PEM fournies et le SHA‑256 du manifeste joint. Le rapport HTML affiche le résultat et l’empreinte. Au rejeu, la bibliothèque contrôle le SHA‑256 de l’original et du manifeste joint, puis relance la vérification locale avec la politique de confiance enregistrée. Le SDK applique les contrôles de validité des certificats au moment du rejeu. `matches_recorded` compare le statut, l’origine, le manifeste actif et le signataire. La version réellement utilisée figure dans `verification.provider_version`. Les dossiers v1 et v2 restent lisibles.

Le test `cy_audio_lab.c2pa` rouvre un dossier déplacé dans un autre processus. Il rejoue une mesure de signal et les deux types de vérification C2PA, puis contrôle le refus d’un manifeste joint ou d’un audio modifié sans changement de taille.

### Détection de voix de synthèse rejouable

`record_case_speech_detection()` applique AASIST à la plage de parole désignée par un `AnalysisSlice`. Le schéma v4 enregistre le score global, les scores par fenêtre, les seuils bas et haut, la révision et le SHA‑256 du modèle ainsi que la version d’ONNX Runtime. Le rapport HTML affiche ces éléments. Les dossiers v1 à v3 restent lisibles.

```cpp
const cy::audio::ModelStore cache(cache_dir);
cy::audio::CaseSpeechDetectionOptions detection;
detection.thresholds = {0.2, 0.8};
dossier.speech_detections.push_back(cy::audio::record_case_speech_detection(
    dossier, case_dir, cache, plage_voix, "voix-1", detection));
cy::audio::save_case(case_dir / "case.json", dossier);

const auto dossier_voix = cy::audio::load_case(case_dir / "case.json");
const auto reprise_voix = cy::audio::replay_case_speech_detection(dossier_voix, case_dir, cache, "voix-1");
```

Le rejeu vérifie le SHA‑256 de l’original ou de l’extrait associé et utilise les seuils enregistrés. Avant l’inférence, le cache vérifie le modèle demandé. Les poids restent dans le cache, et le rejeu s’exécute sans téléchargement. `matches_recorded` compare la décision et les positions en trames exactement, et les scores avec une tolérance absolue de `1e-5`. Une sélection trop courte ou quasi silencieuse peut produire un résultat non concluant sans score.

Avec ONNX activé, configurer `CYAUDIOLAB_TEST_SPEECH_MODEL` avec le chemin de l’export AASIST épinglé active le test hors ligne `cy_audio_lab.speech_reproduction`. `CYAUDIOLAB_TEST_SPEECH_AUDIO` permet d’utiliser un WAV de parole en entrée. Le test enregistre un dossier puis relance l’inférence depuis sa copie déplacée dans un second processus.

## Inspection des conteneurs et de l’encodage

```cpp
const auto chunks = cy::audio::inspect_wave("capture.wav");
const auto broadcast = cy::audio::inspect_bwf("capture.wav");
const auto encoding = cy::audio::inspect_mp3_encoding("examine.mp3");
const auto comparison = cy::audio::compare_mp3_encodings("reference.mp3", "examine.mp3");
```

`inspect_wave()` expose les positions des blocs dans les fichiers RIFF/WAVE, RF64 et BW64. `inspect_bwf()` lit les blocs `bext` dans leur ordre d’apparition. Pour chacun, l’API retourne la description, l’origine, la date et l’heure inscrites, la référence temporelle 64 bits en échantillons, l’UMID, l’historique de codage et les valeurs de sonie des versions compatibles. Les champs de date et d’heure sont repris du fichier. [Spécification BWF](https://tech.ebu.ch/docs/tech/tech3285.pdf), [Tailles RF64/BW64](https://tech.ebu.ch/docs/tech/tech3306.pdf)

`inspect_mp3_encoding()` lit les en-têtes MPEG Layer III pour mesurer les débits des trames, leur étendue dans le fichier et leur empreinte SHA-256. Les tags ID3 de tête, le tag ID3v1 de fin et la trame d’index initiale Xing, Info ou VBRI sont traités séparément. Un préfixe ou suffixe non interprété reste visible dans le profil et rend la comparaison non concluante. [Structure ID3v2](https://id3.org/id3v2.4.0-structure), [Démultiplexeur MP3 de FFmpeg](https://www.ffmpeg.org/doxygen/trunk/mp3dec_8c_source.html)

Sur un MP3 seul, l’inspecteur estime la coupure et son atténuation à partir de la puissance spectrale décodée. Il signale une coupure précoce sous 16,5 kHz sur les flux MPEG‑1 à 44,1 kHz ou plus et à débit constant élevé, au moins 192 kbit/s en stéréo ou 128 kbit/s en mono. Cela peut indiquer une bande passante héritée d’un premier encodage. Un filtre appliqué dès le premier encodage peut produire la même mesure. La détection sans référence reste peu informative pour un réencodage au même débit.

Avec deux MP3, `compare_mp3_encodings()` identifie les trames audio identiques malgré un changement de tags. Si les empreintes diffèrent, il aligne le son décodé et signale deux encodages distincts d’un contenu correspondant quand l’alignement couvre au moins 90 % de chaque piste. La mesure établit une correspondance de contenu, tandis que l’ordre des encodages dépend des éléments de provenance. Le test `cy_audio_lab.encoding` couvre BWF v2, RF64, les réencodages à débit égal et différent, un encodage direct avec et sans filtre et une modification de tags. Un second processus rouvre aussi une copie déplacée du dossier et rejoue les inspections BWF et MP3 ainsi que la comparaison avant et après réencodage.

## Inspection des discontinuités

```cpp
const auto report = cy::audio::inspect_discontinuities("enregistrement.mka");
```

L’inspecteur lit une piste par blocs et conserve uniquement un contexte court du signal. `DiscontinuityOptions::decode` permet de choisir la piste ou de limiter le nombre de trames. Pour deux blocs consécutifs horodatés, la fin attendue du premier est comparée au début observé du second. La tolérance par défaut est de 10 ms, relevée si la résolution de l’horloge du fichier est plus grossière. Un delta positif indique un trou dans le temps média et un delta négatif un chevauchement ou un recul. Le rapport expose le nombre de blocs comparables, car certains horodatages peuvent être absents ou estimés par FFmpeg. [Horodatages des trames FFmpeg](https://ffmpeg.org/doxygen/trunk/structAVFrame.html)

Par défaut, cinq fenêtres de 25 ms servent à comparer le niveau, le rapport entre l’énergie du premier différentiel et celle du signal, la corrélation des canaux adjacents et les sauts entre échantillons. Les changements de niveau, d’équilibre fréquentiel et de corrélation doivent persister sur deux fenêtres de chaque côté. Un marqueur porte l’écart temporel, les mesures du signal, ou les deux si leurs positions coïncident à une fenêtre près. `frame` repère le marqueur dans le PCM décodé et `signal.context` conserve la plage de comparaison. Chaque marqueur désigne un passage à examiner. Les coupes sans rupture mesurable peuvent passer inaperçues. [Bonnes pratiques SWGDE](https://www.swgde.org/documents/published-complete-listing/15-a-001-swgde-best-practices-for-digital-audio-authentication/)

Avec `CYAUDIOLAB_FFMPEG_EXECUTABLE` configuré, le test `cy_audio_lab.discontinuities` vérifie une référence stéréo continue, une coupe à un emplacement connu, une pause mesurée dans une capture de test de ce même signal, et deux réencodages directs en AAC et MP3. Il rouvre aussi un dossier déplacé dans un autre processus et rejoue les observations du signal et des timestamps. Les fichiers sont générés dans le dossier de compilation.

## Comparaison d’enregistrements

```cpp
const auto report = cy::audio::compare_recordings("original.wav", "copie.m4a");
```

`compare_recordings()` accepte deux fichiers ou deux `AudioView`. La version fichier accepte des `DecodeOptions` distinctes pour sélectionner les pistes. `ComparisonOptions` règle le canal utilisé pour chaque fichier, la fréquence de travail, la corrélation minimale et les durées minimales des correspondances et des écarts.

La comparaison cherche des points d’ancrage dans le signal, vérifie chaque correspondance par corrélation normalisée, puis retient une succession de plages ordonnées sur les deux timelines. Chaque plage a sa position en trames natives et son score de corrélation. Le décalage initial est positif quand le premier passage commun se trouve plus tard dans la copie. La méthode tolère un changement de gain et rééchantillonne les deux signaux à une fréquence commune avant l’analyse.

- `missing` indique un passage présent dans la référence et absent de la copie.
- `added` indique un passage de la copie sans correspondance dans la référence, y compris aux extrémités. Un silence ajouté au début apparaît ainsi à la fois dans la localisation de l’ajout et dans le décalage initial.
- `repeated` relie un passage répété dans la copie à sa plage d’origine dans la référence, lorsqu’une autre occurrence est déjà alignée.

Les durées minimales par défaut sont de 200 ms pour établir une correspondance et de 100 ms pour signaler un écart. Les limites de plages sont estimées. Une comparaison sans correspondances est non concluante. Les passages très répétitifs peuvent admettre plusieurs alignements, et une forte dérive ou un changement de vitesse peut empêcher une correspondance. La comparaison conserve les deux signaux décodés en mémoire et peut s’appliquer à des extraits choisis pour les longues pistes.

Le test `cy_audio_lab.comparison` vérifie une copie décalée, coupée et enrichie d’un ajout et d’une répétition, avec un gain et une fréquence d’échantillonnage différents. Il vérifie aussi un décalage négatif et un cas ambigu sur du silence. Un second processus rouvre une copie déplacée du dossier et rejoue la comparaison. Le test contrôle également le refus d’une modification dans chacun des deux fichiers.

## Modèles externes

### Détection de voix de synthèse

`detect_synthetic_speech()` utilise **AASIST**, un détecteur de parole synthétique et de conversion de voix entraîné sur ASVspoof 2019 LA. Activer `-DCYAUDIOLAB_ENABLE_ONNX=ON` à la compilation et fournir le SDK ONNX Runtime avec `OnnxRuntime_ROOT`. Sous Windows, placer aussi `onnxruntime.dll` à côté de l’exécutable. Le modèle ONNX MIT de 1 615 195 octets est téléchargé par WinHTTP au premier appel sur une sélection exploitable. Sa révision et son SHA-256 sont fixés dans la bibliothèque. Les appels suivants relisent le modèle vérifié dans le cache. [Modèle AASIST et licence](https://huggingface.co/SpeechAntiSpoofingBenchmarks/AASIST)

```cpp
const auto recording = cy::audio::decode("extrait.m4a");
cy::audio::ModelStore models(app_cache_directory / "models");
const auto analysis = cy::audio::detect_synthetic_speech(models, recording.audio.view());
```

`SpeechDetectionOptions` permet de choisir une plage et un canal dans le flux décodé, ou de désactiver le téléchargement pour une exécution hors ligne. Le détecteur ramène la sélection à 16 kHz mono et calcule les scores sur des fenêtres de 64 600 échantillons. Une sélection courte d’au moins une seconde est répétée selon le prétraitement d’AASIST. Les coordonnées des segments restent celles du fichier décodé. La valeur globale est le maximum des scores par fenêtre. Les sélections trop courtes ou quasi silencieuses donnent un résultat non concluant. [Prétraitement AASIST](https://github.com/clovaai/aasist/blob/main/data_utils.py)

Les seuils exploratoires sont `0,2` et `0,8`. Lorsque des fenêtres franchissent les deux seuils en sens opposés, l’évaluation est non concluante et tous les scores restent disponibles. Les résultats s’appliquent à des sélections contenant de la parole et indiquent le niveau de suspicion du modèle. Pendant les essais, certaines fenêtres d’un extrait humain ont reçu un score élevé. La fiabilité varie selon la langue, le générateur et les conditions d’enregistrement. [Évaluations AASIST](https://huggingface.co/SpeechAntiSpoofingBenchmarks/AASIST)

`-DCYAUDIOLAB_TEST_SPEECH_ONLINE=ON` active le test d’intégration `cy_audio_lab.speech_online`. Il télécharge le modèle depuis un cache vide, vérifie son empreinte, exécute ONNX et contrôle la réutilisation du cache au second appel.

### Autres modèles

L’application fournit un `ModelDescriptor` avec identifiant, version, tâche, URL HTTPS, licence, taille exacte et SHA-256 attendu. Les valeurs de taille et de hash proviennent du catalogue de confiance de l’application. `ModelStore::download()` transfère le fichier dans un répertoire temporaire du cache, contrôle sa taille et son empreinte, puis le publie dans le cache. L’appel accepte aussi un `ModelTransport` si l’application possède déjà un client réseau. `install()` accepte un fichier téléchargé par un autre moyen.

```cpp
ModelStore store(cache_directory);
const auto artifact = store.download(descriptor);
if (onnx_available()) {
    OnnxWaveformOptions options;
    options.sample_rate = 16000;
    const auto runner = make_onnx_waveform_runner(options);
    const auto assessment = analyze_with_model(store, descriptor, audio, runner);
}
```

Le moteur fourni accepte un graphe ONNX autonome avec une entrée mono `float32` de forme `[samples]` ou `[1, samples]` et une sortie tensorielle de score. Il prend en charge le rééchantillonnage, les fenêtres, les transformations de score et le retour des segments sur la timeline source. Pour les modèles avec d’autres entrées ou prétraitements, l’application peut passer un `ModelRunner` adapté. Les seuils doivent être validés pour le modèle choisi et les conditions d’enregistrement. Le dépôt et la distribution de la bibliothèque contiennent le code du moteur facultatif et aucun poids préentraîné.

## Licence

Le code CyAudioLab est distribué sous [licence MIT](../LICENSE). FFmpeg, ONNX Runtime et les autres dépendances conservent leurs licences respectives. Les modèles et corpus d’évaluation suivent leurs propres conditions de redistribution.

## Plugins (schéma 17)

[`plugin.hpp`](../include/cy_audio_lab/plugin.hpp) définit `Plugin`, `PluginDescriptor`, `PluginRequest`, `PluginResult` et `PluginRegistry`. `CaseDocument::plugin_analyses` (`RecordedPluginAnalysis`) et `CaseDocument::processed_excerpts` (`RecordedProcessedExcerpt`) portent le schéma à 17. `record_case_plugin_analysis()`, `replay_case_plugin_analysis()`, `record_case_processed_excerpt()` et `replay_case_processed_excerpt()` les produisent et les rejouent. `replay_case(document, directory, models, plugins)` les inclut dans la vérification ; sans registre, ils sont signalés comme indisponibles. `CyAudioLab::Tools` (`register_builtin_plugins()`) fournit les 23 outils intégrés, écrits avec CyDSP. Le contrat complet et l’interface C des bibliothèques externes sont décrits dans le [guide des plugins](plugins.fr.md).
