---
id: mcp
title: Connecter un agent par MCP
description: Découvrir les outils audio et la documentation, puis enchaîner des API locales sous contrôle.
section: Référence
order: 44
previous: plugins
next: updates
kind: guide
sourceRevision: 1
---

## Connecter le serveur installé {#connect}

CyAudioLab 0.1.3 inclut `CyAudioLabMCP.exe` sous Windows et `CyAudioLabMCP` sous Linux, à côté de l’exécutable de bureau. Dans un client compatible MCP sur stdio, choisissez cet exécutable et passez `--config`, suivi du chemin absolu du fichier fourni `mcp-host.json`.

La configuration fournie active Code Mode embarqué et l’index documentaire à la demande. Elle ne rend aucun enregistrement accessible automatiquement. Copiez la configuration à un emplacement que vous contrôlez pour la personnaliser ; conservez des chemins documentaires relatifs à cette configuration ou utilisez des chemins absolus.

Ajoutez uniquement les enregistrements à rendre accessibles dans `sources`, par exemple `"recording":"/chemin/enregistrement.wav"`. Sous Windows, utilisez des barres obliques ou des antislashs échappés. `allow` contrôle les catégories appelables : `audio.*`, `analysis.*` et `resources.read` sont inclus. Ajoutez explicitement `processing.*` si un traitement est nécessaire. L’application de bureau n’ouvre pas automatiquement une connexion serveur.

## Découvrir avant d’appeler {#discover}

Demandez à l’agent de lister les catégories avec `cy_tools_search({view:"categories"})`, puis de rechercher dans la catégorie utile et de décrire la fonction choisie. Les catégories indiquent leurs nombres de fonctions. Tous les plugins d’analyse et de traitement installés restent découvrables, y compris les opérations dont la politique refuse l’exécution.

`audio.sources` renvoie les identifiants configurés. Inspectez une source pour choisir son flux audio. Un intervalle de trames est semi-ouvert : `[0,8000]` sélectionne les 8000 premières trames. Les mesures et indices demandent toujours une interprétation ; un traitement renvoie des données audio dérivées sans modifier les originaux ni ajouter de pièce au dossier.

## Ne renvoyer que le résultat utile {#execute}

Code Mode exécute JavaScript dans l’application MCP, sans Node.js, shell ou service JavaScript supplémentaire. L’agent peut appeler `cy_tools_execute` avec ce corps de fonction async :

```js
const ids = await tools.call('audio.sources', {});
const source = ids.sources[0];
const info = await tools.call('audio.probe', {source});
const stats = await tools.call('audio.measure', {source, stream:info.audio_tracks[0].stream});
return {rms:stats.rms, sample_rate:info.audio_tracks[0].sample_rate};
```

Seuls la valeur choisie et le nombre d’appels natifs terminés sont transmis. Pour un résultat volumineux, utilisez le `grep` natif avec `text`, `ignore_case`, `limit` et `context_lines`. Continuez avec `cy_resources_grep`, l’URI et le curseur renvoyés, en gardant les mêmes options. Ne répétez jamais une opération uniquement pour obtenir la page suivante. Les résultats conservés sont privés, bornés et temporaires.

Choisissez `code_mode:false` pour utiliser les outils de découverte et d’appel séparés. Un échec du script ne rejoue et n’annule jamais les opérations déjà terminées. L’annulation des plugins natifs reste coopérative.

## Lire la documentation à la demande {#documentation}

`cy_tools_search({view:"documentation"})` liste le guide IA, la référence MCP et le lien du lecteur CyDoc complet. Seules les métadonnées sont chargées. Lisez les entrées marquées `readable:true` avec `cy_resources_read`. Le lien du lecteur CyDoc est résolu depuis le dossier réellement installé ; ouvrez-le avec un lecteur du client. Ce lien seul ne rend pas chaque page disponible comme ressource MCP.

Le champ `read_file` enregistre explicitement un instantané lisible. `file` et son `fragment` optionnel définissent plutôt un lien vers un lecteur local, sans charger son contenu. Les autres formats de lien restent disponibles par leur URI déclarée. Aucun document n’est téléchargé ou lu simplement parce que son lien apparaît dans l’index.
