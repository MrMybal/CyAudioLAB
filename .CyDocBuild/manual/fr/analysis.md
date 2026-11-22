---
id: analysis
title: Analyser un enregistrement
description: Sélectionner l’audio, examiner le spectre et choisir un outil d’investigation.
section: Investigation
order: 10
sourceRevision: 1
---

## Sélectionner les trames, les canaux et les fréquences {#selection}

Glissez sur la forme d’onde pour sélectionner une plage et cliquez pour positionner le curseur de lecture. La forme d’onde et le spectrogramme partagent la vue temporelle. Les indices commencent à zéro et la fin d’une plage est exclue. Dans **Analyse**, choisissez une piste et un canal, un mixage mono ou une différence de canaux. Pour les outils spectraux, réglez la taille, le pas et la fenêtre FFT. Augmentez le pas ou réduisez la plage pour limiter la taille du spectrogramme.

Choisissez **Lire la sélection** pour écouter. Activez une bande de fréquences pour limiter l’écoute à cette bande. Utilisez **Extrait filtré** ou **Extrait par canal** pour ajouter un WAV dérivé au dossier.

## Mesurer le signal {#measurements}

Lancez **Aperçu du signal** pour enregistrer la forme d’onde, le spectre et le spectrogramme. Utilisez **Pics spectraux**, **Densité spectrale de Welch** ou **Statistiques par canal** pour mesurer les fréquences et niveaux. **Anomalies du signal** repère les passages à écouter, notamment le silence, l’écrêtage et les variations de niveau ou de spectre.

## Examiner la structure et la provenance {#forensic-tools}

| Outil | Indices à examiner |
| --- | --- |
| Discontinuités | Croiser les positions décodées et les timestamps du média avec les ruptures du signal. |
| Comparaison d’enregistrements | Choisir le second fichier audio et examiner les passages alignés, manquants, ajoutés et répétés. |
| Conteneur et encodage | Lire les métadonnées WAV et BWF ou comparer les traces d’encodage MP3. Une coupure est un indice à examiner. |
| Bits de poids faible | Rechercher une activité inhabituelle dans les bits faibles d’un WAV PCM entier. |
| Tonalités DTMF et ENF | Localiser les symboles ou comparer la fréquence du réseau électrique à une référence de cadence connue. |
| Provenance C2PA | Examiner la validation du manifeste et la confiance du signataire. Sélectionner un manifeste joint dans Options lorsqu’il est fourni. |

Dans **Options**, choisissez le fichier auxiliaire requis pour une comparaison. Un JSON de référence ENF comporte `cadence_seconds` et un tableau `frequencies_hz`. Utilisez `null` pour un point absent.

## Évaluer une voix de synthèse {#speech}

Lorsque ONNX Runtime est activé, ouvrez **Options → Modèles**. Téléchargez ou importez les poids de la version épinglée d’AASIST. Sélectionnez une plage de parole et lancez **Voix de synthèse**. Examinez la révision du modèle, le score, les seuils et tout résultat non concluant à la lumière de l’enregistrement et des autres indices.
