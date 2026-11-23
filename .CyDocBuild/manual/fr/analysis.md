---
id: analysis
title: Analyser un enregistrement
description: Sélectionner l’audio, examiner le spectre et choisir un outil d’investigation.
section: Investigation
order: 10
sourceRevision: 2
---

## Parcourir l’enregistrement {#navigation}

La page **Signal** présente toute la piste dans le navigateur placé en haut. La zone encadrée correspond à la partie chargée en détail au-dessous. Cliquez dans le navigateur pour y centrer la vue détaillée, ou faites glisser pour choisir la plage à charger. Les annotations et les constatations y figurent sous forme de repères colorés.

Les vues détaillées partagent le même axe temporel : la bande des repères, la forme d’onde et sa règle, le spectrogramme et le spectre moyen. La molette zoome, Maj+molette fait défiler et le bouton du milieu déplace la vue. Après un fort zoom sur une longue plage, choisissez **Charger la plage visible en pleine résolution** dans la barre d’outils. Cette barre masque ou affiche aussi les repères, le spectrogramme et le spectre, et son réglage **Plancher** masque le bruit de fond du spectrogramme. Le chargement d’une vue n’inscrit rien dans le dossier.

## Sélectionner le temps, les canaux et les fréquences {#selection}

Faites glisser sur la forme d’onde pour sélectionner un passage. Un clic place le curseur et efface la sélection ; un double-clic l’efface aussi. L’onglet **Sélection** de l’inspecteur affiche la plage en temps ou en trames : les trames commencent à zéro et la fin d’une plage est exclue. Choisissez **Piste entière** pour tout analyser.

Sous **Canaux**, choisissez un canal unique, le mixage mono ou la différence de deux canaux. Sous **Bande de fréquences**, activez une bande ou choisissez un préréglage comme la voix téléphonique ou le ronflement secteur.

Appuyez sur **Espace** ou choisissez **Lire la sélection** pour écouter. Lorsqu’une bande est activée, la lecture est filtrée sur cette bande. Sans sélection, la lecture part du curseur.

## Lancer une analyse {#measurements}

Ouvrez l’onglet **Analyser**. Les outils sont regroupés par usage et se recherchent par nom ou par description. La carte de l’outil choisi explique ce qu’il mesure, la partie de la piste qu’il lit, les canaux et la bande qu’il utilise et les fichiers dont il a besoin. Les outils spectraux présentent la taille FFT, le recouvrement et la fenêtre, avec la résolution fréquentielle et temporelle obtenue.

Choisissez **Lancer l’analyse** ou appuyez sur **Ctrl+Entrée**. Un message indique quoi corriger lorsqu’un réglage n’est pas valable. Chaque résultat est inscrit dans le dossier avec la version de son analyseur, sa plage et ses réglages.

Lancez **Aperçu du signal** pour enregistrer la forme d’onde, le spectre et le spectrogramme d’une plage. Utilisez **Pics spectraux**, **Densité spectrale de Welch** ou **Statistiques par canal** pour les mesures de fréquence et de niveau. **Anomalies du signal** repère les passages à écouter, dont les silences, l’écrêtage et les variations de niveau ou de spectre.

## Examiner la structure et la provenance {#forensic-tools}

| Outil | Éléments à examiner |
| --- | --- |
| Discontinuités | Comparer les positions décodées et les horodatages du média avec les ruptures du signal. L’outil lit toujours depuis le début de la piste. |
| Comparaison d’enregistrements | Choisir le second enregistrement et examiner les passages alignés, manquants, ajoutés et répétés. |
| Conteneur et encodage | Examiner les métadonnées WAV et BWF ou les traces d’encodage MP3. Avec un second enregistrement, comparer deux encodages MP3. Une coupure est un indice à vérifier. |
| Bits de poids faible | Examiner le PCM entier pour repérer une activité inhabituelle dans les bits faibles. |
| Tonalités DTMF et ENF | Repérer les symboles de tonalité ou comparer la trace de fréquence du réseau électrique à une référence de cadence connue. |
| Provenance C2PA | Examiner la validation du manifeste et la confiance du signataire, éventuellement avec un manifeste joint. |

Les outils qui demandent un autre fichier affichent un bouton **Choisir…** dans leur carte ; ces fichiers se règlent aussi dans **Réglages**. Un JSON de référence ENF comporte `cadence_seconds` et un tableau `frequencies_hz`. Utilisez `null` pour un point absent.

## Lire les résultats {#results}

La page **Résultats** liste chaque résultat enregistré avec sa plage et un court résumé. Filtrez la liste par texte ou par type. Sélectionnez un résultat pour lire son détail : graphiques pour les spectres, spectrogrammes, formes d’onde et traces ENF, tableaux pour les constatations, discontinuités, écarts de comparaison, symboles DTMF et segments de voix. **Afficher dans le signal** et les boutons fléchés des tableaux sélectionnent le passage et l’affichent dans la page Signal.

## Évaluer une voix de synthèse {#speech}

Lorsque ONNX Runtime est activé, ouvrez **Réglages** et installez les poids épinglés d’AASIST par téléchargement ou importation. Sélectionnez une plage de parole et lancez **Voix de synthèse**. Examinez la révision du modèle, le score, les seuils et tout résultat non concluant à la lumière de l’enregistrement et des autres indices : le score est un indice, pas une preuve.
