---
id: plugins
title: Ajouter des plugins
description: Ajouter des outils d’analyse et de traitement en gardant les dossiers reproductibles.
section: Référence
order: 40
previous: troubleshooting
next: updates
kind: guide
sourceRevision: 3
---

## Outils intégrés et externes {#plugin-kinds}

Au-delà des analyses classiques, chaque outil de l’onglet **Analyser** et de la chaîne de **Traitements** est un plugin. CyAudioLab est livré avec des plugins intégrés écrits avec la bibliothèque CyDSP, et charge des plugins externes au démarrage. Un plugin est :

- soit une **analyse**, dont le résultat (mesures, événements, courbes, tableaux et remarques) est enregistré dans le dossier et rejoué lors de la vérification ;
- soit un **traitement**, utilisé par la chaîne d’écoute et par les extraits traités enregistrés dans le dossier.

Les plugins externes portent la mention « externe » dans la liste des outils.

## Installer un plugin {#install}

Copiez la bibliothèque du plugin (`.dll` sous Windows, `.so` sous Linux) compilée pour votre plateforme dans l’un de ces dossiers, puis redémarrez CyAudioLab :

- le dossier `plugins` placé à côté de l’exécutable CyAudioLab, pour tous les utilisateurs de cette installation ;
- le dossier `plugins` de vos données CyAudioLab, pour votre seul compte.

**Réglages > Plugins** liste chaque outil chargé avec son type, sa version et son origine. La section ouvre les deux dossiers et indique les bibliothèques qui n’ont pas pu être chargées, avec la raison. Un outil dont l’identifiant est déjà utilisé est refusé.

Si une bibliothèque manque dans la liste, suivez [le dépannage des plugins](doc:troubleshooting#plugins). Installer une autre révision ne rend pas un ancien dossier reproductible : gardez la bibliothèque exacte utilisée par ce dossier.

## Reproductibilité {#plugin-replay}

Pour chaque résultat de plugin, le dossier enregistre l’identifiant du plugin, sa version et le jeu complet de paramètres. Pour un plugin externe, il enregistre aussi le SHA-256 du fichier de la bibliothèque. **Vérifier le dossier** rejoue le résultat avec le plugin installé et compare les mesures :

- avec le même plugin, la même version et la même bibliothèque, le résultat est rejoué normalement et doit concorder ;
- si le plugin manque, si sa version diffère ou si sa bibliothèque a changé, le résultat est marqué **indisponible** : il n’est ni confirmé ni contredit. Installez le plugin qui l’a produit pour le vérifier.

Quand vous transmettez un dossier, joignez-y une copie des plugins externes utilisés.

## Écrire un plugin {#develop}

Un plugin est une bibliothèque partagée qui exporte la fonction C `cyal_plugin_entry`. Il décrit ses outils en JSON (identifiant, version, paramètres, entrées) et échange avec CyAudioLab des échantillons bruts et des résultats JSON. Il peut donc être écrit dans tout langage capable d’exporter des fonctions C. Dans les sources, le guide `docs/plugins.fr.md` et l’exemple `examples/plugins/example_plugin.cpp` décrivent l’interface et le format des résultats. Ils précisent aussi les règles qui gardent les résultats rejouables : calcul déterministe, numéros de trames absolus pour les événements, et nouvelle version à chaque changement d’algorithme.
