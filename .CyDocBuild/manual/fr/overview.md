---
id: overview
title: Manuel CyAudioLab
description: Ouvrir un enregistrement et choisir le parcours d’investigation.
section: Premiers pas
order: 0
previous:
next: quickstart
kind: guide
sourceRevision: 5
---

CyAudioLab examine des enregistrements locaux et conserve les mesures et pièces nécessaires à leur rejeu. L’interface autonome présente le même moteur d’analyse que celui proposé aux applications C++.

Commencez par [votre première investigation](doc:quickstart). Un fichier audio local suffit ; le parcours de base ne demande ni modèle ni service en ligne. Un **dossier** est un manifeste JSON des fichiers sources, annotations et analyses enregistrées, accompagné des éventuels fichiers dérivés. Ouvrir un enregistrement ne suffit pas à sauvegarder un dossier.

```image
{"id":"desktop","src":"assets/workbench.png","alt":"Page Signal de CyAudioLab avec le navigateur de piste, la forme d’onde, le spectrogramme, le spectre et l’inspecteur Analyser","controls":"minimal"}
```

## L’espace de travail {#workspace}

La fenêtre garde la même disposition sur toutes les pages :

- La **barre de menus** regroupe les commandes de fichier, de dossier, d’analyse, d’affichage et d’aide avec leurs raccourcis clavier.
- La **barre de commandes** ouvre un audio ou un dossier, enregistre le dossier, lit ou arrête l’audio et affiche la position du curseur, la sélection et le traitement en cours. Survolez un bouton pour lire son action et son raccourci.
- La **barre latérale** passe d’une page d’investigation à l’autre : **Vue d’ensemble**, **Signal**, **Résultats**, **Annotations** et **Intégrité**. Un badge compte les résultats et les annotations ou indique la dernière vérification.
- La **barre d’état** résume le fichier actif, son format, son SHA-256 et l’état d’enregistrement du dossier.

Les traitements longs s’exécutent en arrière-plan. La barre de commandes affiche leur progression et un bouton d’annulation ; appuyez sur **Échap** pour annuler. Une analyse lancée pendant un autre traitement attend dans une file.

## Ouvrir un enregistrement {#open-recording}

Choisissez **Ouvrir un fichier audio** dans la **Vue d’ensemble**, appuyez sur **Ctrl+O** ou déposez un fichier sur la fenêtre. CyAudioLab calcule le SHA-256 du fichier, décode toute la piste pour tracer sa vue d’ensemble et charge en détail les 30 premières secondes. L’original n’est jamais modifié.

La **Vue d’ensemble** liste alors les pièces du dossier avec leur format, leur durée et leur empreinte, puis le conteneur, les pistes et les métadonnées du fichier actif. **Examiner** permet de passer à un autre fichier du dossier.

## Choisir un parcours {#workflows}

- [Première investigation](doc:quickstart) : ouvrir un fichier, mesurer un passage et enregistrer un dossier vérifiable.
- Le **tri rapide** de la vue d’ensemble lance l’inspection du conteneur, les statistiques par canal, la recherche d’anomalies et de discontinuités et le contrôle de provenance sur toute la piste.
- [Examiner et écouter le signal](doc:analysis#selection) avec une sélection de temps, de canaux ou de fréquences.
- [Comparer des enregistrements et contrôler la provenance](doc:analysis#forensic-tools).
- [Isoler un son ou réduire un bruit continu](doc:tools#noise-walkthrough).
- [Enregistrer, rouvrir et vérifier un dossier](doc:evidence#replay).
- [Résoudre un problème](doc:troubleshooting) de chargement, d’écoute, de modèle ou de vérification.

La carte **Étapes suivantes** de la vue d’ensemble suit l’enchaînement habituel : décrire le dossier, ouvrir, analyser, annoter, enregistrer, vérifier, rédiger les conclusions et exporter.

### Carte de l’investigation {#workflow-map}

Suivez les connexions pour comprendre l’enchaînement des tâches. Chaque nœud mène à son guide. **Explorer le graphe** permet de déplacer et de zoomer la vue ; la vue textuelle donne accès aux mêmes connexions sans utiliser le canevas.

```graph
{"id":"investigation-map","nodes":[{"id":"open","title":"Ouvrir et décrire","description":"Identifier l’original et décrire le dossier.","x":0,"y":0,"outputs":[{"id":"next","label":"Suite","type":"exec"}],"link":"doc:quickstart#first-case"},{"id":"measure","title":"Sélectionner et mesurer","description":"Écouter l’original, sélectionner une plage et enregistrer une analyse.","x":340,"y":0,"inputs":[{"id":"in","label":"Original","type":"exec"}],"outputs":[{"id":"next","label":"Annoter","type":"exec"},{"id":"listen","label":"Écoute","type":"exec"}],"link":"doc:analysis#selection"},{"id":"isolate","title":"Isoler un son","description":"Créer une aide à l’écoute dérivée en conservant l’original.","x":340,"y":300,"inputs":[{"id":"in","label":"Sélection","type":"exec"}],"outputs":[{"id":"next","label":"Conserver","type":"exec"}],"link":"doc:tools#regions"},{"id":"save","title":"Annoter et enregistrer","description":"Conserver ensemble le manifeste et ses fichiers dérivés.","x":700,"y":0,"inputs":[{"id":"in","label":"Notes","type":"exec"}],"outputs":[{"id":"next","label":"Vérifier","type":"exec"}],"link":"doc:evidence#save"},{"id":"verify","title":"Rejouer et exporter","description":"Contrôler les empreintes et les mesures avant d’exporter les conclusions.","x":1040,"y":0,"inputs":[{"id":"in","label":"Dossier","type":"exec"}],"link":"doc:evidence#replay"}],"links":[{"from":["open","next"],"to":["measure","in"]},{"from":["measure","next"],"to":["save","in"]},{"from":["measure","listen"],"to":["isolate","in"]},{"from":["isolate","next"],"to":["save","in"]},{"from":["save","next"],"to":["verify","in"]}],"title":"Parcours d’investigation"}
```

## Lire ce manuel {#reading}

Dépliez un sujet dans l’arbre pour afficher ses sous-pages. **Précédent** et **Suivant** suivent le parcours d’introduction ; le sommaire mène aux rubriques de la page courante. **Ctrl+K** ouvre la recherche, à filtrer au besoin par type de contenu ou langage de code. Le passage entre anglais et français conserve le sujet et la rubrique explicite. **Mon espace** contient les favoris et notes personnels du lecteur ; ils sont distincts des annotations du dossier dans CyAudioLab.

## Décrire le dossier {#case-details}

Choisissez **Ajouter les détails** dans la carte **Détails du dossier** de la vue d’ensemble, ou **Dossier → Détails du dossier…**. Saisissez la référence du dossier, l’enquêteur ou l’expert, l’organisme, le demandeur, la date de réception de la pièce et ses conditions d’acquisition (scellés, supports, chaîne de traçabilité), puis vos conclusions. Ces informations ouvrent le rapport HTML. Les modifier n’invalide pas une vérification : elles ne changent aucune mesure.

## Points d’intérêt {#points-of-interest}

La carte **Points d’intérêt** regroupe les indices de tous les outils qui tombent à moins d’une seconde les uns des autres. Les instants où plusieurs outils différents concordent, par exemple un saut de niveau trouvé par la recherche de discontinuités et un écrêtage trouvé par la recherche d’anomalies, apparaissent en premier. Cliquez sur un temps pour afficher cet instant dans la page Signal.

## Réglages et journal d’activité {#options}

**Réglages** change la langue, le thème, la densité et la taille du texte, choisit les fichiers complémentaires de certaines analyses et gère le modèle facultatif de détection de voix de synthèse. La page indique aussi le dossier de données qui contient les modèles, les préférences et le journal. Le **Journal d’activité** liste les opérations et erreurs récentes et peut être copié.

[Installation et mises à jour](doc:updates) · [Migration depuis Ed25519](doc:updates#migration)

## Raccourcis clavier {#shortcuts}

| Raccourci | Action |
| --- | --- |
| Ctrl+O / Ctrl+Maj+O | Ouvrir un fichier audio / un dossier |
| Ctrl+S / Ctrl+Maj+S | Enregistrer le dossier / l’enregistrer sous un autre nom |
| Espace | Lire ou arrêter |
| L | Répéter le passage |
| Origine | Curseur au début de la sélection |
| Ctrl+Entrée | Lancer l’analyse choisie |
| F5 | Vérifier le dossier |
| Échap | Annuler le traitement en cours |
| Ctrl+1 … Ctrl+5 | Aller à une page |
| F1 | Ouvrir ce manuel |
