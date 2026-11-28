---
id: tools
title: Isoler et analyser les sons
description: Régions du spectrogramme, chaîne de traitements et outils d’analyse intégrés.
section: Investigation
order: 15
parent: analysis
previous: analysis
next: evidence
kind: guide
sourceRevision: 2
---

Choisissez d’abord une tâche : [isoler un son](doc:tools#regions), [réduire un bruit continu](doc:tools#noise-walkthrough), [chercher des traces de montage](doc:tools#authenticity) ou [mesurer des niveaux et tonalités](doc:tools#measurement-tools). Le catalogue suivant explique ce que mesure chaque outil et les limites de son interprétation.

## Entourer un son sur le spectrogramme {#regions}

Maintenez **Maj** et faites glisser la souris sur le spectrogramme pour entourer un son en temps et en fréquence : une voix derrière une musique, une tonalité, un moteur, un clic. Vous pouvez aussi activer l’**Outil région** dans la section **Régions du spectrogramme** de l’onglet **Sélection**, puis glisser sans Maj. Chaque région apparaît sous forme de cadre numéroté. Tracez-en plusieurs pour isoler plusieurs sons ensemble.

La section liste les régions et propose :

- **Écouter seulement les régions** et **Écouter sans les régions** : le passage est joué en atténuant tout ce qui est hors des régions (ou dedans), avec des bords adoucis en temps et en fréquence ;
- **Mesurer les régions** : enregistre l’énergie, la fréquence de crête et la fréquence centrale, la largeur de bande, la durée et le rapport signal sur bruit de chaque région ;
- **Enregistrer le son isolé dans le dossier** : écrit le son isolé dans un fichier WAV à côté du dossier et enregistre comment il a été produit ;
- **Annoter la première région** : prépare une annotation avec sa plage de temps et sa bande de fréquences ;
- **Utiliser la première région comme échantillon de bruit**, pour les outils qui apprennent le bruit de fond.

Les régions sont une aide de travail. Elles ne sont pas enregistrées dans le dossier, sauf à travers les résultats et les extraits qui les utilisent.

## Traiter ce que vous entendez {#processing}

La liste **Traitements**, sous **Écouter**, construit une chaîne de filtres appliqués dans l’ordre à ce que vous entendez. Choisissez **Ajouter un traitement…**, activez ou désactivez chaque étape avec son interrupteur, ouvrez-la pour régler ses paramètres et déplacez-la avec les flèches. La chaîne s’applique à chaque lecture, y compris l’écoute des régions, avant le gain et la normalisation.

La chaîne ne change que ce que vous entendez. **Enregistrer le passage traité dans le dossier** l’exécute sur le passage sélectionné et enregistre le WAV mono obtenu, avec les plugins, les versions et les réglages utilisés. La vérification le recalcule et le compare au fichier enregistré. Un extrait traité est une aide à l’écoute dérivée de la pièce, jamais une pièce.

## Filtres de restauration et d’isolation {#filters}

Ajoutez ces étapes à la chaîne de **Traitements**. Chaque étape affiche ses réglages quand vous l’ouvrez.

- **Suppression du ronflement secteur** retire le ronflement à 50 ou 60 Hz et ses harmoniques avec des filtres coupe-bande étroits. En mode **Automatique**, il détecte 50 ou 60 Hz et affine la fréquence exacte sur les 30 premières secondes, même quand la fréquence du réseau dérive légèrement.
- **Réduction de bruit** soustrait un bruit de fond stable. Pour un meilleur résultat, donnez-lui un **échantillon de bruit**, c’est-à-dire un passage qui ne contient que le bruit de fond : **Utiliser la sélection** dans ses réglages, ou la première région du spectrogramme. Sinon, il estime le bruit sur le dixième le plus calme du passage. Des réglages plus forts retirent plus de bruit, mais créent plus d’artefacts.
- **Égaliseur** combine des filtres passe-haut et passe-bas, trois cloches réglables et des préréglages : bande téléphonique (300–3400 Hz), présence de la voix, suppression du grondement et suppression du souffle.
- **Contrôle du niveau** propose trois modes :
  - un nivelleur, qui remonte les passages faibles vers un niveau cible sans faire pomper le fond ;
  - un compresseur ;
  - un expandeur, qui abaisse ce qui reste sous le seuil.

  Chaque mode se termine par un limiteur à -1 dBFS.
- **Suppression des clics** remplace par interpolation les clics très courts (quelques échantillons).
- **Réparation de l’écrêtage** reconstruit avec une courbe douce les crêtes écrêtées des courtes saturations, puis baisse le niveau pour que les crêtes restaurées tiennent.
- **Outils de canaux** garde le canal gauche ou droit, le signal central (G+D) ou latéral (G−D), ou le centre des deux canaux après alignement de leur retard. Placez-le en premier dans la chaîne : il remplace le choix des canaux de la sélection.
- **Annulation d’une référence** retire de la pièce un son connu, comme une chanson ou une émission de radio ou de télévision. Il lui faut l’enregistrement de référence, à choisir dans **Enregistrement de référence**, dans les réglages de l’étape ou dans **Réglages > Fichiers complémentaires des analyses**. Il trouve où la pièce se situe dans la référence, puis un filtre adaptatif soustrait la référence telle qu’elle a atteint le micro. Les tonalités stables de la pièce peuvent perdre environ 1 dB.
- **Sélection spectrale** garde seulement, ou retire, les régions tracées sur le spectrogramme. Les boutons des régions l’utilisent.
- **Séparation harmonique et percussive** garde les sons tenus (voix, tonalités) ou les sons brefs (clics, impacts, pas).

## Tutoriel : réduire un bruit de fond continu {#noise-walkthrough}

**Objectif :** rendre un passage plus audible en conservant l’original et la méthode de traitement. Partez d’un enregistrement ouvert contenant le son recherché et un court passage du même bruit de fond seul. Sans un tel échantillon, le filtre peut en estimer un, mais contrôlez soigneusement ses artefacts.

```steps
{"items":[{"title":"Apprendre le bruit","body":"Sélectionnez le passage de bruit seul sur la forme d’onde. Ajoutez **Réduction de bruit** aux **Traitements**, ouvrez ses réglages et choisissez **Utiliser la sélection** comme échantillon de bruit.","result":"L’étape dispose d’un échantillon de bruit issu de cet enregistrement.","troubleshooting":"Choisissez un échantillon sans parole ni son à préserver ; ces composantes risqueraient aussi d’être atténuées."},{"title":"Comparer le résultat d’écoute","body":"Sélectionnez le passage d’intérêt. Écoutez-le avec l’étape activée, puis désactivez-la et réécoutez. Réglez la force avec modération.","result":"Vous pouvez comparer l’écoute traitée et originale au même passage. N’augmentez plus la force lorsque la parole ou les transitoires se déforment."},{"title":"Conserver la dérivation","body":"Utilisez **Enregistrer le passage traité dans le dossier**, puis sauvegardez le dossier. Ajoutez une annotation expliquant l’utilité de l’extrait.","result":"Un WAV mono dérivé et ses réglages de traitement sont enregistrés. La vérification peut le recalculer ; l’original reste inchangé.","troubleshooting":"Conservez le fichier dérivé avec le répertoire **cyaudiolab-assets/** du manifeste. Voir [les fichiers du dossier](doc:evidence#case-files)."}]}
```

Pour un son localisé en temps et en fréquence, utilisez plutôt [les régions du spectrogramme](doc:tools#regions). Aucune des deux méthodes ne démontre l’authenticité ; fondez les conclusions sur l’original et les mesures enregistrées.

## Outils d’authenticité {#authenticity}

Ces analyses cherchent des traces de montage ou d’un encodage antérieur. Chaque résultat précise ses limites dans ses remarques. Un résultat négatif ne prouve jamais qu’un enregistrement est original.

- **Historique de compression** mesure la largeur de bande effective (là où le spectre chute) et la compare aux fréquences de coupure habituelles des encodeurs. Il cherche ensuite la grille de trames que le MP3 (576 échantillons) et, en option, l’AAC (1024 échantillons) laissent dans l’audio décodé. Un score net à un décalage indique que l’audio est passé par cet encodeur, même si le fichier est aujourd’hui un WAV. Les débits élevés (320 kbit/s), le rééchantillonnage et l’ajout de bruit peuvent masquer ces traces.
- **Cohérence du bruit de fond** suit le plancher de bruit et la forme spectrale du fond par segments d’environ une seconde. Un changement brusque de plancher ou de forme, comparé sur plusieurs segments avant et après, révèle souvent un raccord, même quand la coupure elle-même est propre. Une parole ou une musique continue sans pauses fait monter le plancher mesuré.
- **Passages répétés** trouve les parties de l’enregistrement copiées ailleurs dans le même enregistrement (montage par copier-coller). Il indexe des repères construits sur les pics spectraux saillants, ignore les sons continus comme le ronflement secteur, et confirme chaque candidat par la corrélation des formes d’onde. Chaque répétition indique la copie, l’original et leur similarité. Une copie étirée dans le temps ou mélangée à d’autres sons peut lui échapper.

## Outils acoustiques {#acoustics}

- **Écho et réverbération** calcule le cepstre pour trouver une copie retardée du signal (un écho) et sa force, puis refait la mesure par segments. Un segment dont l’écho dominant diffère suggère un changement de pièce ou un raccord. La hauteur de la voix, le ronflement secteur et les sons périodiques créent aussi des pics cepstraux.
- **Spectre long terme** moyenne le spectre de la sélection par tiers d’octave, sixièmes d’octave ou bandes fines. Il donne le centroïde spectral, le point de coupure à 95 % de l’énergie et les fréquences de coupure basse et haute. Avec un enregistrement de référence fait par l’appareil supposé, il trace les deux spectres et leur différence, et donne l’écart RMS, la corrélation et le plus grand écart.

## Parole et événements {#speech-events}

- **Activité vocale** repère les passages qui contiennent des sons de type parole. Il utilise l’énergie de la bande téléphonique (300–3400 Hz) au-dessus d’un plancher de bruit glissant et la platitude spectrale. Il donne la durée totale de parole et les segments. Il détecte de l’énergie, pas des mots : une parole continue pendant plusieurs secondes fait monter son estimation du plancher.
- **Hauteur et formants** suit la fréquence fondamentale de la voix toutes les 10 ms (méthode YIN) et estime les trois premiers formants par prédiction linéaire sur les trames voisées. **Afficher les courbes sur le spectrogramme** trace ces courbes sur le spectrogramme. Les formants sont indicatifs et supposent un seul locuteur : ce n’est pas une identification du locuteur.
- **Événements impulsionnels** trouve les coups de feu, les impacts, les claquements de porte et les clics : des montées brusques du niveau en quelques millisecondes au-dessus du fond qui précède. Chaque événement indique son niveau crête, son temps de montée, son temps de décroissance, sa durée et son facteur de crête. Le tableau liste les intervalles entre les événements et leur régularité.

## Mesures {#measurement-tools}

- **Mesure de région** mesure une bande sur la sélection, ou chaque région tracée sur le spectrogramme. Il donne l’énergie de la bande (un sinus pleine échelle se lit à -3 dBFS), la fréquence de crête et la fréquence centrale, la largeur à -10 dB, la durée et le rapport signal sur bruit face à la même bande dans le reste du passage. Il trace aussi la fréquence dominante sous forme de courbe.
- **Sonie et crête vraie** mesure la sonie intégrée (LUFS), la plage de sonie, les sonies momentanée et à court terme maximales, la crête vraie (suréchantillonnage 4x) et la crête d’échantillon, selon l’UIT-R BS.1770 et l’EBU R128. Ce n’est pas un appareil certifié ; au-delà de deux canaux, il utilise des poids unitaires.
- **Tonalité et distorsion** mesure la tonalité dominante de la sélection, ou de la bande. Il donne sa fréquence précise, son niveau, sa distorsion harmonique (THD et THD+N), ainsi que sa stabilité et sa dérive sur des segments de 100 ms.
- **Champ stéréo** compare les deux premiers canaux par segments : corrélation, retard entre les canaux (GCC-PHAT dans ±5 ms) et équilibre des niveaux. Il signale les canaux identiques (un mono présenté comme stéréo), une polarité inversée et les changements brusques de retard ou de corrélation, qui peuvent révéler un montage ou un autre appareil.

## Structure du fichier {#structure}

**Structure du fichier** lit le conteneur lui-même, sans décoder l’audio :

- les blocs RIFF/RF64/BW64 WAVE, avec leurs textes INFO et BWF ;
- les blocs AIFF ;
- les atomes MP4/M4A/MOV, avec leurs dates et leurs balises d’encodeur ;
- les blocs FLAC et les commentaires Vorbis ;
- les pages Ogg, avec leurs sommes de contrôle ;
- les balises MP3, avec l’en-tête Xing/LAME.

Le tableau liste chaque élément avec sa position et sa taille. Les remarques signalent ce qui mérite attention :

- une balise d’encodeur comme Lavf (le fichier a été écrit par FFmpeg) ou LAME ;
- un logiciel d’édition ;
- des dates de création et de modification différentes ou nulles ;
- des données après le dernier élément ;
- une troncature.

Il complète **Conteneur et encodage**, qui contrôle en détail la structure des WAV et des MP3.
