---
id: evidence
title: Enregistrer et rejouer un dossier
description: Conserver les annotations, les empreintes d’origine et le bilan de rejeu.
section: Investigation
order: 20
sourceRevision: 3
---

## Consigner les observations {#annotations}

Dans la page **Signal**, sélectionnez un passage ou placez le curseur, ouvrez l’onglet **Annoter** et choisissez **Nouvelle annotation**. Donnez-lui un libellé et une note. Sélectionnez le canal ou la combinaison de canaux concernés et, si utile, une bande de fréquences. Les annotations apparaissent sous forme de repères au-dessus de la forme d’onde et dans le navigateur.

La page **Annotations** liste les annotations de tous les fichiers du dossier. Sélectionnez-en une pour la modifier ou la supprimer ; double-cliquez pour afficher le passage. Les enregistrements d’analyse conservent les versions des analyseurs, les trames sélectionnées, les réglages et les valeurs mesurées.

## Enregistrer le manifeste et ses fichiers {#save}

Choisissez **Enregistrer le dossier** (**Ctrl+S**) pour écrire un manifeste JSON. Conservez les fichiers originaux à leurs emplacements enregistrés. Le dossier s’appuie sur les chemins et les SHA-256 pour retrouver et contrôler ses sources. Gardez le répertoire `cyaudiolab-assets/` à côté du manifeste pour conserver les extraits dérivés et les manifestes C2PA joints qui y ont été copiés. La barre de commandes et la barre d’état signalent les modifications non enregistrées.

## Vérifier et exporter {#replay}

Ouvrez la page **Intégrité** et choisissez **Vérifier le dossier**, ou appuyez sur **F5**. La vérification contrôle les sources et fichiers dérivés puis relance les mesures enregistrées. La page indique combien de fichiers ont été vérifiés et combien d’analyses ont été reproduites, les SHA-256 attendus et observés et le statut de chaque analyse. La page **Résultats** affiche aussi le statut de chaque résultat.

Un écart indique la valeur enregistrée, la valeur recalculée et la tolérance appliquée. Le rapport distingue une mesure divergente d’une analyse bloquée ou indisponible. En cas d’annulation, la vérification s’arrête à son prochain point de contrôle.

Choisissez **Exporter le rapport HTML** pour obtenir un dossier lisible et **Exporter le rejeu en JSON** pour conserver un bilan exploitable par un programme. Gardez le manifeste JSON pour rouvrir le dossier.

Le rapport s’ouvre sur les détails du dossier et vos conclusions. Sous **Contenu du rapport**, dans la page Intégrité, choisissez s’il inclut les annotations et l’historique des analyses ; choisissez les résultats avec **Inclure dans le rapport** dans la page Résultats. Les résultats omis restent dans le dossier et dans la vérification, et le rapport indique combien ont été écartés.
