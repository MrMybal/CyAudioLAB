---
id: quickstart
title: Votre première investigation
description: Ouvrir un enregistrement, mesurer un passage et enregistrer un dossier vérifiable.
section: Premiers pas
parent: overview
order: 1
previous: overview
next: analysis
kind: guide
sourceRevision: 1
---

Ce tutoriel part d’un enregistrement local pour obtenir un dossier sauvegardé et un rapport lisible. Préparez CyAudioLab installé, un fichier audio pris en charge tel qu’un WAV et un dossier accessible en écriture. Les outils utilisés ici ne demandent ni poids AASIST ni plugin externe.

## Ouvrir, mesurer et annoter {#first-case}

```steps
{"items":[{"title":"Ouvrir l’enregistrement","body":"Appuyez sur **Ctrl+O** et choisissez le fichier audio. Attendez la fin du chargement, puis ouvrez **Signal**.","result":"La Vue d’ensemble liste le fichier et son SHA-256. Signal affiche le navigateur de la piste entière et les 30 premières secondes en détail.","troubleshooting":"Si le chargement échoue ou dure longtemps, consultez [l’ouverture et la navigation](doc:troubleshooting#loading)."},{"title":"Sélectionner et écouter","body":"Faites glisser sur un court passage de la forme d’onde. Dans **Sélection**, vérifiez la plage temporelle et les canaux. Appuyez sur **Espace** pour écouter, puis arrêtez la lecture.","result":"L’inspecteur indique la plage sélectionnée. La lecture permet d’entendre le passage avant traitement.","troubleshooting":"Si rien n’est audible, vérifiez [la lecture](doc:troubleshooting#playback)."},{"title":"Enregistrer une mesure","body":"Dans **Analyser**, choisissez **Statistiques par canal** et appuyez sur **Ctrl+Entrée**. Ouvrez **Résultats** et sélectionnez le nouveau résultat.","result":"Un résultat enregistré indique la plage mesurée, les réglages et les niveaux par canal. Afficher la forme d’onde seule ne créerait pas cet enregistrement.","troubleshooting":"Si l’exécution est bloquée, lisez la portée et les entrées requises par l’outil. Voir [les réglages d’analyse](doc:analysis#measurements)."},{"title":"Expliquer l’observation","body":"Revenez au passage dans **Signal**. Dans **Annoter**, choisissez **Nouvelle annotation**, donnez-lui un libellé et décrivez ce que vous avez entendu ou mesuré. Ajoutez les détails du dossier depuis la **Vue d’ensemble**.","result":"Un repère apparaît sur le passage et l’annotation figure dans **Annotations**. Distinguez une observation de son interprétation."}]}
```

## Enregistrer, rouvrir et vérifier {#save-and-verify}

```steps
{"items":[{"title":"Enregistrer le dossier","body":"Appuyez sur **Ctrl+S** et choisissez un nom de fichier JSON dans votre dossier de travail. Gardez l’audio original à son emplacement enregistré et tout répertoire **cyaudiolab-assets/** à côté du JSON.","result":"Le dossier ne signale plus de modifications non enregistrées. Le JSON est le fichier à rouvrir, contrairement au rapport exporté."},{"title":"Rouvrir le dossier enregistré","body":"Appuyez sur **Ctrl+Maj+O** et choisissez ce manifeste JSON.","result":"Le fichier source, l’annotation et la mesure enregistrée sont de nouveau accessibles.","troubleshooting":"Si une source manque, rétablissez son chemin enregistré ; voir [les fichiers sources et le rejeu](doc:troubleshooting#replay)."},{"title":"Vérifier et exporter","body":"Appuyez sur **F5** ou choisissez **Vérifier le dossier** dans **Intégrité**. Lisez les statuts des sources et analyses, puis choisissez **Exporter le rapport HTML**.","result":"Avec la même source et le même analyseur, les empreintes et les mesures concordent. Le rapport contient les résultats choisis et les détails du dossier.","troubleshooting":"Un écart et une analyse indisponible demandent des remèdes différents : voir [la vérification](doc:troubleshooting#replay)."}]}
```

Poursuivez avec [la navigation et l’analyse du signal](doc:analysis), ou suivez [le tutoriel de réduction du bruit](doc:tools#noise-walkthrough). Pour transmettre un dossier, consultez [les fichiers à conserver ensemble](doc:evidence#case-files).
