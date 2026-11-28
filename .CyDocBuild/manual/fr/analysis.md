---
id: analysis
title: Analyser un enregistrement
description: Sélectionner l’audio, examiner le spectre et choisir un outil d’investigation.
section: Investigation
order: 10
previous: quickstart
next: tools
kind: guide
sourceRevision: 5
---

Ce guide aide à choisir une plage, enregistrer une mesure et interpréter son affichage. Pour créer un premier dossier complet, suivez [le tutoriel d’introduction](doc:quickstart).

## Parcourir l’enregistrement {#navigation}

La page **Signal** présente toute la piste dans le navigateur placé en haut. La zone encadrée correspond à la partie chargée en détail au-dessous. Cliquez dans le navigateur pour y centrer la vue détaillée, ou faites glisser pour choisir la plage à charger. Les annotations et les constatations y figurent sous forme de repères colorés.

La bande des repères, la forme d’onde et le spectrogramme partagent la navigation temporelle. Le spectre moyen porte les fréquences sur son axe horizontal. La molette zoome, Maj+molette fait défiler et le bouton du milieu déplace la vue. Après un fort zoom sur une longue plage, choisissez **Charger la plage visible en pleine résolution** dans la barre d’outils. Cette barre masque ou affiche aussi les repères, le spectrogramme et le spectre, et son réglage **Plancher** masque le bruit de fond du spectrogramme. Le chargement d’une vue n’inscrit rien dans le dossier.

Les fichiers PCM non compressés (WAV, W64, AIFF) sont lus directement à la position demandée : la fin d’un long enregistrement se charge aussi vite que son début. Les formats compressés sont décodés depuis leur début afin de garder des numéros de trames exacts. Une vue détaillée couvre au plus environ 12 millions de trames, soit environ 4 minutes à 48 kHz.

### Comprendre les graphiques {#plots}

| Vue | Lecture | Question utile |
| --- | --- | --- |
| Forme d’onde | Temps horizontalement, amplitude verticalement | Où se produit un clic, un silence ou un changement de niveau ? |
| Spectrogramme | Temps horizontalement, fréquence verticalement, niveau par la couleur | Y a-t-il une tonalité continue, des harmoniques ou un événement bref à large bande ? |
| Spectre moyen / densité de Welch | Fréquence horizontalement, niveau ou densité de puissance verticalement | Quelles fréquences dominent le passage sélectionné ? |

Vérifiez la plage, le mélange de canaux et les unités avant de comparer des graphiques. Une FFT plus grande distingue des fréquences proches mais étale davantage un événement dans le temps ; une FFT plus petite localise les événements brefs mais sépare moins bien les fréquences voisines. Un autre plancher ou une autre échelle de couleurs change l’affichage, pas le signal original. Une coupure spectrale seule ne démontre pas un historique de montage.

## Mesurer sur le spectrogramme {#measure}

Survolez le spectrogramme pour lire le temps, la fréquence et le niveau sous le pointeur. Un clic droit pose une référence de mesure : l’info-bulle affiche alors aussi l’écart de temps (avec la cadence de répétition correspondante), l’écart de fréquence et l’écart de niveau. Elle sert à mesurer l’espacement des harmoniques, la durée d’une tonalité ou la cadence d’un bruit périodique. Le bouton règle de la barre d’outils efface la référence. Le bouton d’échelle passe l’axe des fréquences en échelle logarithmique, qui étale les basses fréquences où se trouvent le ronflement secteur et les fondamentales de la voix ; Ctrl+molette zoome en fréquence.

## Sélectionner le temps, les canaux et les fréquences {#selection}

Faites glisser sur la forme d’onde pour sélectionner un passage. Un clic place le curseur et efface la sélection ; un double-clic l’efface aussi. L’onglet **Sélection** de l’inspecteur affiche la plage en temps ou en trames : les trames commencent à zéro et la fin d’une plage est exclue. Choisissez **Piste entière** pour tout analyser.

Sous **Canaux**, choisissez un canal unique, le mixage mono ou la différence de deux canaux. Sous **Bande de fréquences**, activez une bande ou choisissez un préréglage comme la voix téléphonique ou le ronflement secteur.

Appuyez sur **Espace** ou choisissez **Lire la sélection** pour écouter. Lorsqu’une bande est activée, la lecture est filtrée sur cette bande. Sans sélection, la lecture part du curseur.

La section **Écoute** propose des aides pour les enregistrements difficiles : **Boucle** répète le passage (aussi avec **L** ou le bouton de boucle de la barre de commandes), **Vitesse** ralentit ou accélère la lecture de 0,25x à 2x (la hauteur du son change aussi), **Normaliser** remonte le passage à une crête de -1 dBFS, **Gain** ajoute jusqu’à 30 dB et **Réduction de bruit** soustrait le bruit continu estimé sur les parties les plus calmes du passage. Les préréglages de bande, comme la voix téléphonique, la suppression du grondement (passe-haut) ou du souffle (passe-bas), filtrent ce que vous entendez. Ces aides ne changent que ce que vous entendez : elles ne modifient jamais la pièce ni les résultats enregistrés, et la réduction de bruit peut créer des artefacts ; ne jugez donc jamais la pièce sur un audio traité. La liste **Traitements**, sous ces aides, ajoute des filtres de restauration et d’isolation, et la section **Régions du spectrogramme** isole un son tracé sur le spectrogramme : voir [Isoler et analyser les sons](doc:tools).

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

La page **Résultats** liste chaque résultat enregistré avec sa plage et un court résumé. Filtrez la liste par texte ou par type. Sélectionnez un résultat pour lire son détail : graphiques pour les spectres, spectrogrammes, formes d’onde et traces ENF, tableaux pour les constatations, discontinuités, écarts de comparaison, symboles DTMF et segments de voix. **Afficher dans le signal** et les boutons fléchés des tableaux sélectionnent le passage et l’affichent dans la page Signal. Une comparaison d’enregistrements dessine aussi les deux enregistrements l’un au-dessus de l’autre, avec les passages alignés reliés et les passages manquants, ajoutés et répétés mis en évidence. **Inclure dans le rapport** choisit si le résultat figure dans le rapport HTML.

## Évaluer une voix de synthèse {#speech}

Lorsque ONNX Runtime est activé, ouvrez **Réglages → Modèle de détection de voix de synthèse**. **Installer le modèle partagé** demande la révision épinglée d’AASIST à CyModelHub ou rejoint son téléchargement en cours ; **Importer un fichier modèle** vérifie un fichier ONNX local pour travailler hors ligne. Le fichier partagé est utilisé en lecture seule, après contrôle de sa taille et de son SHA-256 attendus. Consultez [le dépannage du modèle](doc:troubleshooting#models) si le catalogue ou le modèle est indisponible.

Sélectionnez une plage de parole et lancez **Voix de synthèse**. Examinez la révision du modèle, le score, les seuils et tout résultat non concluant à la lumière de l’enregistrement et des autres indices : le score est un indice, pas une preuve.
