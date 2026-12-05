---
audience: internal
---

# Intégration CyMCPSDK 0.8.0

Le projet fournit une bibliothèque optionnelle `CyAudioLab::MCP` et le serveur
natif `CyAudioLabMCP` sur stdio. L’application SDL3 ne lance aucun serveur
implicitement. Le moteur Core et ses dossiers d’enquête restent indépendants.
La [référence détaillée anglaise](mcp.md) décrit les contrats et les limites.

## Compiler

```sh
cmake -S . -B build/mcp -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCYAUDIOLAB_BUILD_MCP_SERVER=ON \
  -DCYAUDIOLAB_CYMCP_SOURCE_DIR=/deps/CyMCPSDK \
  -DCYMCP_BUILD_CODE_MODE=ON
cmake --build build/mcp --parallel 4
ctest --test-dir build/mcp --parallel 4 --output-on-failure
```

Fournir FFmpeg et nlohmann-json comme pour Core. Sous Windows, utiliser une
invite VS 2022 avec `FFmpeg_ROOT` et `CYAUDIOLAB_JSON_INCLUDE_DIR`. Sans chemin
source, CMake recherche un package CyMCPSDK exactement 0.8.0. Pour les plugins
intégrés, activer `CYAUDIOLAB_BUILD_TOOLS` et fournir `CYAUDIOLAB_CYDSP_SOURCE_DIR`.
La bibliothèque MCP est disponible dans les builds source par `add_subdirectory` ;
le package Core installé reste inchangé.

`CYMCP_BUILD_CODE_MODE` vaut ON par défaut lorsque l’intégration est compilée ; OFF reste disponible. Le réglage d’exécution `code_mode`
choisit le gateway : false conserve ToolGateway dans tous les builds ; true
nécessite un build ON et sélectionne CodeModeGateway. Un binaire OFF refuse
explicitement true. Compiler et tester les deux configurations dans des dossiers
distincts. QuickJS-NG 0.18.0 est lié statiquement, sans Node.js, shell, service ou
processus auxiliaire. Pour compiler hors ligne, renseigner
`CYMCP_QUICKJS_SOURCE_DIR` avec les sources figées par le SDK.

Windows/Linux peuvent utiliser le serveur stdio. Android embarque la bibliothèque
avec `CYAUDIOLAB_BUILD_MCP=ON`, le serveur OFF, le NDK 26+ et un FFmpeg Android
correspondant. L’intégration Core/CodeMode n’active ni UI ni transport de bureau.
L’activation de Code Mode ne fournit pas les dépendances audio Android.

## Configurer l’hôte

Copier [l’exemple JSON](../examples/mcp-host.json), renseigner les identifiants
de sources et lancer `CyAudioLabMCP --config /chemin/absolu/host.json`.
Les chemins de fichiers sont relatifs au JSON. Le champ file du lecteur CyDoc est résolu en URI encodée au démarrage, depuis le dossier de la configuration.

| Option | Valeur par défaut / rôle |
| --- | --- |
| `allow` | Vide, refus des opérations et lectures ; noms exacts ou préfixes `audio.*`, `analysis.*`, `processing.*` |
| `sources` | Vide ; identifiant opaque → fichier choisi par l’hôte |
| `plugin_libraries` | Vide ; bibliothèques explicitement choisies avant le démarrage |
| `code_mode` | true dans la configuration livrée ; sinon disponibilité du module compilé |
| `max_decoded_samples` | 16777216 par entrée sélectionnée, canaux compris ; dépassement refusé |
| `page_size` | 20 fonctions/catégories/documents |
| `inline_bytes` | 16384 ; au-delà, ressource privée retenue |
| `result_bytes` | 67108864 au total, 128 résultats selon le défaut SDK |
| `result_ttl_ms` | 300000 ; expiration sans rejeu |
| `documentation` | Absente/désactivée ; index optionnel |
| `trace_file` | Absent ; capture explicite si CyInsight est compilé |

Accorder `resources.read` pour les documents enregistrés et les résultats privés
de la connexion. Les métadonnées montrent toutes les opérations ; leur exécution
reste soumise au registre, à ses politiques et à ses schémas. Le serveur stdio
représente un utilisateur local de confiance. Séparer processus/configurations
entre utilisateurs. Un hôte embarqué fournit ses propres politiques et principaux
authentifiés ; il peut restreindre les sources, y compris `reference.source`.
Tous les identifiants du catalogue configuré sont découvrables par la connexion.

## Découvrir, appeler et filtrer

```json
{"name":"cy_tools_search","arguments":{"view":"categories"}}
{"name":"cy_tools_search","arguments":{"category":"audio","query":"RMS"}}
{"name":"cy_tools_describe","arguments":{"name":"audio.measure"}}
{"name":"cy_tools_call","arguments":{"name":"audio.measure","arguments":{"source":"recording","frames":[0,8000]}}}
```

Cinq outils sont transmis au démarrage, six avec Code Mode. Les catégories
`audio`, `analysis`, `processing` proviennent du premier préfixe et exposent leurs
nombres de fonctions. Suivre nextCursor avec les mêmes filtres. Tous les plugins
installés conservent leur opération, leurs descriptions et leurs paramètres.
La façade expose sept opérations audio : sources, formats, probe, measure,
waveform, spectrum, scan. L’hôte peut ajouter d’autres opérations réelles au
registre ; les mutations de dossiers et téléchargements ne sont pas exportés.

Les sélections utilisent un identifiant source, un stream optionnel, un intervalle
de frames semi-ouvert et un canal/mix. Décrire le plugin pour connaître ses
paramètres, bande, régions et références. Les traitements renvoient les données
audio sans modifier l’original ni enregistrer de preuve d’enquête.

```json
{"name":"cy_tools_call","arguments":{"name":"audio.formats","arguments":{},"grep":{"text":"wav","ignore_case":true,"limit":2,"context_lines":1}}}
```

Ce grep natif exécute la commande une seule fois. Continuer avec
cy_resources_grep, resource.uri, nextCursor et les mêmes options, sans rejouer
la commande. Recherche littérale, repli ASCII, 1–100 correspondances et 0–5 lignes
de contexte. Curseur de 60 s indépendant du TTL du résultat. Une dernière page
vide est possible. Suivre les manifestes/morceaux avec cy_resources_read.
ResultFilterFailed signifie que la commande s’est déjà exécutée. Aucun grep
externe n’est lancé.

Le corps async suivant s’exécute dans cy_tools_execute et ne renvoie que le RMS :

```js
const ids = await tools.call('audio.sources', {});
const source = ids.sources[0];
const p = await tools.call('audio.probe', {source});
const s = await tools.call('audio.measure', {source, stream:p.audio_tracks[0].stream});
return {rms:s.rms};
```

La VM est neuve par appel, sans API implicite de fichiers, réseau, environnement
ou Node. Les API tools.search/describe et resources.read/grep restent disponibles.
Le filtre de tools.call agit avant le transfert dans la VM. Les limites SDK sont
conservées ; les plugins sont sérialisés entre VM. Annulations et échéances sont
propagées via CallContext, callbacks de décodage, OperationControl et PluginContext.
L’annulation native reste coopérative ; aucun appel terminé n’est rejoué.

## Documentation et traces

Activer documentation.enabled avec des entries non vides. Les champs id, title,
uri sont requis ; kind, format, mime_type, description, language, version sont
optionnels. CyDoc, Markdown, HTML, PDF, OpenAPI et les formats personnalisés
restent des métadonnées. view:documentation ne lit ni ne télécharge les documents.
Seul read_file enregistre explicitement une ressource lisible : sa taille est
vérifiée au démarrage (16 Mio maximum), puis un instantané immuable est chargé
à la première lecture autorisée. readable reflète aussi la politique d’accès.
Fournir des pages textuelles en complément du lien CyDoc pour une lecture MCP
complète ; le lien du lecteur seul ne donne pas accès à tout le bundle.

Les CLI externes utilisent leur configuration MCP native sur stdio. Les outils
dynamiques conviennent aux adaptateurs compatibles, dont Codex app-server ;
Codex exec, Claude Code et ACP utilisent MCP natif. Aucun fallback silencieux.
Un hôte C++ transmet les outils ET les ressources du même gateway au serveur.

`CYMCP_ENABLE_INSIGHT=ON` réutilise le runtime partagé CyInsightLib 0.1.1 figé
par CyMCPSDK. L’exécutable possède une session unique, optionnelle, dont la durée
de vie englobe registres et workers. Les bibliothèques ne créent aucune session.
Les noms de traces sont statiques ; aucun argument, script, lien ou résultat n’est
tracé. Déployer un seul runtime partagé et sa licence. Sans instrumentation,
aucune dépendance CyInsight ni évaluation des arguments des macros.

Les tests couvrent les deux gateways, droits/schémas, annulations/propriétaires,
audio et plugins réels, documentation différée, grep paginé, concurrence, chaînes
d’API et protocole stdio. Les captures instrumentées vérifient l’absence des
données sentinelles. Les dossiers de test sont distincts pour le CTest parallèle.

La distribution 0.1.3 inclut le serveur et mcp-host.json à côté de l’exécutable de bureau. Code Mode et documentation.enabled y sont activés. Lancez le serveur avec --config et le chemin de cette configuration. Une copie personnalisée doit adapter les chemins relatifs. Le champ file d’une entrée documentaire construit un lien local encodé ; fragment conserve la route du lecteur. read_file reste une autorisation distincte de lecture.
