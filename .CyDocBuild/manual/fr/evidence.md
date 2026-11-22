---
id: evidence
title: Enregistrer et rejouer un dossier
description: Conserver les annotations, les empreintes d’origine et le bilan de rejeu.
section: Investigation
order: 20
sourceRevision: 1
---

## Consigner les observations {#annotations}

Dans **Annotations**, créez une annotation sur une position ou une plage en trames. Renseignez le libellé et la note. Indiquez le canal ou la combinaison de canaux et, au besoin, une bande de fréquences. Les analyses enregistrées conservent les versions des analyseurs, la sélection, les réglages et les valeurs mesurées.

## Enregistrer le manifeste et ses pièces {#save}

Choisissez **Dossier → Enregistrer le dossier** pour écrire un manifeste JSON. Conservez les fichiers originaux à leurs emplacements enregistrés. Le dossier s’appuie sur les chemins et les SHA-256 pour retrouver et contrôler ses sources. Gardez le répertoire `cyaudiolab-assets/` à côté du manifeste pour conserver les extraits dérivés et les manifestes C2PA joints qui y ont été copiés.

## Rejouer et exporter {#replay}

Rouvrez le JSON enregistré et choisissez **Rejouer le dossier**. Le rejeu contrôle les sources et fichiers dérivés puis relance les mesures enregistrées. L’onglet **Rejeu** affiche les SHA-256 attendus et observés, le statut de chaque analyse et ses écarts.

Chaque écart donne la valeur enregistrée, la valeur recalculée et la tolérance effective. Le bilan distingue une différence de mesure d’une analyse bloquée ou indisponible. En cas d’annulation, le rejeu actif s’arrête à son prochain point de contrôle.

Choisissez **Exporter le rapport HTML** pour obtenir un dossier lisible et **Exporter le rejeu en JSON** pour conserver un bilan exploitable par un programme. Gardez le manifeste JSON pour rouvrir le dossier.
