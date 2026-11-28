---
id: troubleshooting
title: Résoudre un problème
description: Vérifier le chargement, l’écoute, les modèles facultatifs, le rejeu et le lecteur hors ligne.
section: Aide
order: 30
previous: evidence
next: plugins
kind: guide
sourceRevision: 1
---

Partez du symptôme ci-dessous. Après chaque remède, répétez l’action et vérifiez le résultat attendu. Utilisez le [Journal d’activité](doc:overview#options) pour conserver l’erreur exacte si le problème persiste.

## Un fichier ne s’ouvre pas, ou la navigation est lente {#loading}

```details
{"title":"L’ouverture échoue","body":"**Contrôle et remède :** Vérifiez que le fichier existe toujours, est lisible et utilise un format audio pris en charge par votre build. Lisez l’erreur de décodage dans le Journal d’activité. Essayez un WAV connu comme lisible pour distinguer un problème de fichier d’un problème d’installation.\n\n**Résultat attendu :** Le fichier apparaît dans la Vue d’ensemble avec sa durée et son SHA-256."}
```

```details
{"title":"Un fichier long prend du temps à s’ouvrir","body":"**Contrôle et remède :** La vue d’ensemble initiale décode toute la piste. Attendez la fin de la progression, ou annulez avec Échap avant d’ouvrir un autre fichier.\n\n**Résultat attendu :** Le traitement se termine et le navigateur de la piste entière apparaît."}
```

```details
{"title":"L’accès à la fin d’un fichier compressé est lent","body":"**Contrôle et remède :** Les positions exactes en trames imposent un décodage depuis le début. Choisissez une plage plus courte et laissez finir le chargement ; zoomer seul ne charge pas davantage d’échantillons.\n\n**Résultat attendu :** La plage encadrée apparaît en détail."}
```

```details
{"title":"Une forme d’onde zoomée manque de détail","body":"**Contrôle et remède :** Utilisez **Charger la plage visible en pleine résolution**. Une vue détaillée est limitée à environ 12 millions de trames.\n\n**Résultat attendu :** La nouvelle vue détaillée couvre le passage demandé, dans cette limite."}
```

## La lecture est silencieuse ou le son est différent {#playback}

1. Vérifiez le périphérique de sortie et son volume, puis sélectionnez un passage contenant un signal audible.
2. Dans **Sélection**, vérifiez **Canaux** et **Bande de fréquences**. Une différence de canaux peut annuler des canaux identiques ; une bande étroite peut exclure le son recherché.
3. Désactivez les étapes de traitement et les aides à l’écoute pour comparer. Revenez à la vitesse 1x ; les autres vitesses changent aussi la hauteur.
4. Relisez le même passage, puis ne réactivez que les aides nécessaires.

**Résultat attendu :** le passage original est audible avec les canaux choisis. Si seul le traitement pose problème, réduisez sa force ou remplacez son échantillon de bruit. Voir [le tutoriel de réduction du bruit](doc:tools#noise-walkthrough).

## Une analyse ne peut pas démarrer {#analysis}

Lisez la carte de l’outil choisi dans **Analyser** : corrigez la plage ou les réglages et fournissez le fichier requis avec **Choisir…**. La comparaison d’enregistrements demande un second audio ; la comparaison ENF demande une référence de cadence compatible. Une référence ENF utilise `cadence_seconds` et un tableau `frequencies_hz`, avec `null` pour les points absents.

Une analyse lancée pendant un autre traitement attend dans la file. Une fonction facultative absente diffère d’une tâche en attente : **Voix de synthèse** demande un build avec ONNX et son modèle ; la vérification C2PA demande la prise en charge C2PA. Installer les poids n’ajoute pas ONNX Runtime à un build qui en est dépourvu.

**Résultat attendu :** **Lancer l’analyse** démarre l’outil et crée un résultat dans **Résultats**. Si une fonction facultative est absente, utilisez un build qui l’inclut ou poursuivez avec les autres outils.

## Le modèle de voix de synthèse est indisponible {#models}

Ouvrez **Réglages → Modèle de détection de voix de synthèse** et lisez les statuts du modèle local et partagé.

- **Catalogue inaccessible :** utilisez **Télécharger CyModelHub** pour accéder à son setup officiel, ou vérifiez l’installation du service. Un emplacement personnalisé peut être indiqué par `CYMODELHUB_SERVICE` avant de lancer CyAudioLab.
- **Modèle partagé absent :** choisissez **Installer le modèle partagé**, attendez son téléchargement et sa vérification, puis **Actualiser les modèles**.
- **Travail hors ligne :** utilisez **Importer un fichier modèle** avec le fichier ONNX épinglé exact. L’application vérifie sa taille et son SHA-256 attendus ; une autre conversion ou révision d’AASIST n’est pas interchangeable.
- **Modèle toujours refusé :** conservez l’erreur d’intégrité et procurez-vous de nouveau le fichier correspondant. Ne renommez pas un autre modèle pour contourner un échec de contrôle.

**Résultat attendu :** les Réglages indiquent un modèle local ou partagé vérifié et **Voix de synthèse** peut s’exécuter sur une plage de parole. Lisez son score avec [les limites d’interprétation](doc:analysis#speech).

## La vérification du dossier signale un problème {#replay}

```details
{"title":"Source manquante","body":"**Contrôle et remède :** Rétablissez l’original à son chemin enregistré. Le manifeste le référence ; il ne l’embarque pas.\n\n**Résultat attendu :** La vérification peut lire la source et comparer son SHA-256."}
```

```details
{"title":"Empreinte source différente","body":"**Contrôle et remède :** Vérifiez si le fichier a été remplacé, modifié ou réencodé. Restaurez l’original exact depuis votre copie conservée.\n\n**Résultat attendu :** L’empreinte observée correspond à celle enregistrée. Un nouvel encodage ne contient pas les mêmes octets."}
```

```details
{"title":"Fichier dérivé manquant","body":"**Contrôle et remède :** Restaurez **cyaudiolab-assets/** à côté du manifeste sauvegardé, en conservant son contenu.\n\n**Résultat attendu :** Les extraits dérivés et les manifestes joints sont retrouvés."}
```

```details
{"title":"Analyse indisponible ou bloquée","body":"**Contrôle et remède :** Rétablissez l’analyseur, le modèle épinglé ou la version et la bibliothèque exactes du plugin externe. Lisez le diagnostic.\n\n**Résultat attendu :** L’analyse s’exécute de nouveau ; ses mesures peuvent alors être comparées."}
```

```details
{"title":"Mesure divergente","body":"**Contrôle et remède :** Lisez la valeur attendue, la valeur observée et la tolérance appliquée. Vérifiez les entrées, la version de l’analyseur et les paramètres avant de conclure.\n\n**Résultat attendu :** L’environnement rétabli reproduit le résultat, ou l’écart persistant est documenté dans le rapport."}
```

Relancez **F5** après correction. Exporter un rapport ne répare pas un dossier ; conservez [le manifeste et ses dépendances](doc:evidence#case-files) pour le rouvrir et le vérifier.

## Un plugin externe n’apparaît pas {#plugins}

Dans **Réglages → Plugins**, ouvrez les dossiers de plugins et lisez les éventuels diagnostics de chargement. Vérifiez que la bibliothèque se trouve dans l’un de ces dossiers, correspond à la plateforme et à l’architecture, dispose de ses dépendances d’exécution et ne reprend pas un identifiant d’outil existant. Redémarrez CyAudioLab après son installation.

**Résultat attendu :** l’outil apparaît avec sa version et son origine dans les Réglages et dans Analyser ou Traitements. Pour un ancien dossier, utilisez [le plugin exact enregistré](doc:plugins#plugin-replay).

## Le manuel est vide, ou une illustration manque {#reader}

Ouvrez **Documentation/Documentation.html** depuis l’installation ou le dépôt extrait. Gardez le répertoire **DocData/** complet à côté, avec ses scripts, styles et ressources ; copier le HTML seul ne suffit pas. Au besoin, restaurez le dossier Documentation complet depuis la même distribution et rouvrez-le. Aucun serveur web n’est nécessaire.

**Résultat attendu :** l’arbre des pages, le sélecteur anglais/français, la capture et le graphe d’investigation fonctionnent localement. **Ctrl+K** recherche dans le manuel ; la vue textuelle d’un graphe donne accès aux nœuds sans déplacer le canevas. Si F1 ne trouve pas le manuel depuis l’application, vérifiez que le dossier Documentation se trouve à côté de son exécutable.

## Conserver les informations utiles au support {#support}

Notez la version de l’application, le système d’exploitation, l’erreur exacte, l’outil choisi, la plage et l’action en échec. Joignez l’extrait pertinent du Journal d’activité. Pour un problème du lecteur, indiquez aussi le lien de la page et la version du navigateur. Relisez les chemins, détails du dossier et captures avant de les partager dans les tickets du projet.
