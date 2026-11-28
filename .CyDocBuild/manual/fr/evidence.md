---
id: evidence
title: Enregistrer et rejouer un dossier
description: Conserver les annotations, les empreintes d’origine et le bilan de rejeu.
section: Investigation
order: 20
parent: analysis
previous: tools
next: troubleshooting
kind: guide
sourceRevision: 4
---

## Consigner les observations {#annotations}

Dans la page **Signal**, sélectionnez un passage ou placez le curseur, ouvrez l’onglet **Annoter** et choisissez **Nouvelle annotation**. Donnez-lui un libellé et une note. Sélectionnez le canal ou la combinaison de canaux concernés et, si utile, une bande de fréquences. Les annotations apparaissent sous forme de repères au-dessus de la forme d’onde et dans le navigateur.

La page **Annotations** liste les annotations de tous les fichiers du dossier. Sélectionnez-en une pour la modifier ou la supprimer ; double-cliquez pour afficher le passage. Les enregistrements d’analyse conservent les versions des analyseurs, les trames sélectionnées, les réglages et les valeurs mesurées.

## Enregistrer le manifeste et ses fichiers {#save}

Choisissez **Enregistrer le dossier** (**Ctrl+S**) pour écrire un manifeste JSON. Conservez les fichiers originaux à leurs emplacements enregistrés. Le dossier s’appuie sur les chemins et les SHA-256 pour retrouver et contrôler ses sources. Gardez le répertoire `cyaudiolab-assets/` à côté du manifeste pour conserver les extraits dérivés et les manifestes C2PA joints qui y ont été copiés. La barre de commandes et la barre d’état signalent les modifications non enregistrées.

### Fichiers à conserver ensemble {#case-files}

| Élément | Rôle | Nécessaire pour rouvrir ou rejouer ? |
| --- | --- | --- |
| Manifeste JSON du dossier | Sources, annotations, réglages et résultats enregistrés | Oui |
| Audio original | Octets sources aux chemins enregistrés | Oui ; le manifeste ne contient pas l’audio |
| `cyaudiolab-assets/` à côté du manifeste | Extraits dérivés et manifestes joints copiés | Oui, si le dossier les utilise |
| Plugins externes exacts / modèles épinglés | Répéter les analyses qui en dépendent | Pour ces analyses |
| HTML / JSON de rejeu exportés | Lire les conclusions / examiner le bilan de rejeu | Ne remplace pas le manifeste du dossier |

Le schéma distingue les entrées nécessaires à la vérification et les rapports produits. Il ne représente pas une archive autonome : les chemins des originaux doivent toujours être accessibles.

```diagram
{"type":"flow","title":"Des fichiers du dossier au rapport","description":"La vérification contrôle les empreintes des sources et recalcule les analyses enregistrées à partir des entrées du dossier ; les rapports décrivent le résultat.","nodes":[{"id":"original","label":"Audio original","x":20,"y":20},{"id":"manifest","label":"JSON du dossier et fichiers dérivés","x":20,"y":160},{"id":"verify","label":"Vérifier empreintes et mesures","x":330,"y":90},{"id":"report","label":"Rapport HTML et JSON de rejeu","x":640,"y":90}],"edges":[{"from":"original","to":"verify"},{"from":"manifest","to":"verify"},{"from":"verify","to":"report"}]}
```

## Vérifier et exporter {#replay}

Ouvrez la page **Intégrité** et choisissez **Vérifier le dossier**, ou appuyez sur **F5**. La vérification contrôle les sources et fichiers dérivés puis relance les mesures enregistrées. La page indique combien de fichiers ont été vérifiés et combien d’analyses ont été reproduites, les SHA-256 attendus et observés et le statut de chaque analyse. La page **Résultats** affiche aussi le statut de chaque résultat.

Un écart indique la valeur enregistrée, la valeur recalculée et la tolérance appliquée. Le rapport distingue une mesure divergente d’une analyse bloquée ou indisponible. En cas d’annulation, la vérification s’arrête à son prochain point de contrôle.

La vérification établit si les mesures sauvegardées peuvent être reproduites avec ces entrées et analyseurs. Elle ne démontre ni l’authenticité de l’enregistrement ni la justesse d’une interprétation. Pour une source manquante, une empreinte différente ou un analyseur indisponible, suivez [les contrôles de rejeu](doc:troubleshooting#replay).

Choisissez **Exporter le rapport HTML** pour obtenir un dossier lisible et **Exporter le rejeu en JSON** pour conserver un bilan exploitable par un programme. Gardez le manifeste JSON pour rouvrir le dossier.

Le rapport s’ouvre sur les détails du dossier et vos conclusions. Sous **Contenu du rapport**, dans la page Intégrité, choisissez s’il inclut les annotations et l’historique des analyses ; choisissez les résultats avec **Inclure dans le rapport** dans la page Résultats. Les résultats omis restent dans le dossier et dans la vérification, et le rapport indique combien ont été écartés.
