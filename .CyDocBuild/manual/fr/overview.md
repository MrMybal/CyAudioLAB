---
id: overview
title: Manuel CyAudioLab
description: Ouvrir un enregistrement et choisir le parcours d’investigation.
section: Premiers pas
order: 0
sourceRevision: 1
---

CyAudioLab examine des enregistrements locaux et conserve les mesures et pièces nécessaires à leur rejeu. L’interface autonome présente le même moteur d’analyse que celui proposé aux applications C++.

```image
{"id":"desktop","src":"assets/workbench.png","alt":"CyAudioLab affiche la forme d’onde, le spectrogramme et le spectre d’un enregistrement de test généré","controls":"minimal"}
```

## Ouvrir un enregistrement {#open-recording}

Lancez l’application autonome et choisissez **Ouvrir un fichier audio**. L’application affiche les 30 premières secondes et liste les pistes audio signalées par le décodeur. L’onglet **Source** indique le conteneur, le codec, les métadonnées des pistes et le SHA-256. Si le dossier contient plusieurs fichiers, utilisez **Dossier → Choisir la source** pour passer de l’un à l’autre.

## Choisir un parcours {#workflows}

- [Examiner et écouter le signal](doc:analysis#selection) avec une sélection en trames ou en fréquences.
- [Comparer des enregistrements et vérifier la provenance](doc:analysis#forensic-tools).
- [Enregistrer, rouvrir et rejouer un dossier](doc:evidence#replay).

## Préférences et diagnostic {#options}

Dans **Options**, changez la langue, le thème ou la taille du texte. Le même onglet permet de choisir les fichiers auxiliaires et de gérer le modèle de voix facultatif. **Diagnostics** affiche les opérations et erreurs récentes et permet de copier le journal.
