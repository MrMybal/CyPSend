---
id: quickstart
title: Réussir un premier transfert
description: Copier un petit dossier avec l’exemple fourni, puis vérifier sa réutilisation lors d’un second envoi.
section: Bien démarrer
parent: overview
order: 20
previous: installation#build
next: transfers#receive
kind: guide
sourceRevision: 1
---

## Objectif et prérequis {#goal}

Utilisez `cypsend_demo` pour copier un petit dossier entre deux pairs dans un même processus. Vous retrouverez le fichier reçu, puis répéterez l’offre sans renvoyer le contenu identique. Cet exemple local utilise Loopback : il ne relie pas deux ordinateurs et ne démontre pas un backend réseau.

Partez des sources de CyPSend, avec CyTransport disponible comme expliqué dans [Compiler et intégrer](doc:installation#requirements). Utilisez un nouveau dossier de travail et des fichiers jetables. Exécutez les commandes ci-dessous depuis le dossier source de CyPSend.

## Préparer et compiler {#prepare}

```steps
{"items":[{"title":"Compiler l’exemple","body":"Exécutez `cmake --preset dev`, puis `cmake --build --preset dev --target cypsend_demo`.","result":"L’exécutable `cypsend_demo` apparaît dans `build/dev/bin/` (sous `Debug/` avec Visual Studio).","troubleshooting":"Si CMake ne trouve pas CyTransport, suivez [la configuration de la dépendance](doc:installation#build). Si la cible d’exemple est absente, activez `CYPSEND_BUILD_EXAMPLES` et BLAKE3, et fournissez CyTransport Loopback."},{"title":"Créer un petit dossier source","body":"Utilisez une des commandes de préparation ci-dessous pour placer un fichier texte jetable dans `build/tutorial/source`.","result":"Le dossier source contient `message.txt`. La destination se trouve en dehors de ce dossier source.","troubleshooting":"Ne placez pas la réception dans le dossier proposé à l’envoi : utilisez le dossier distinct `build/tutorial/received` indiqué ci-dessous."}]}
```

```tabs
{"items":[{"label":"Windows / PowerShell","description":"Préparer un petit fichier d’entrée jetable.","lang":"powershell","code":"New-Item -ItemType Directory -Path build/tutorial/source -Force | Out-Null\nSet-Content -Path build/tutorial/source/message.txt -Value 'Bonjour depuis CyPSend'"},{"label":"Linux / shell","description":"Préparer le même dossier depuis un shell.","lang":"bash","code":"mkdir -p build/tutorial/source\nprintf 'Bonjour depuis CyPSend\\n' > build/tutorial/source/message.txt"}]}
```

## Envoyer et vérifier le résultat {#send}

```tabs
{"items":[{"label":"Windows / PowerShell","description":"Lancer l’exécutable Debug produit par Visual Studio.","lang":"powershell","code":"./build/dev/bin/Debug/cypsend_demo.exe build/tutorial/source build/tutorial/received --limit 4 --streams 2"},{"label":"Linux / shell","description":"Lancer l’exécutable issu d’un générateur à configuration unique.","lang":"bash","code":"./build/dev/bin/cypsend_demo build/tutorial/source build/tutorial/received --limit 4 --streams 2"}]}
```

```steps
{"items":[{"title":"Lire l’offre","body":"L’exemple affiche une offre d’Alice et l’accepte automatiquement au nom de Bob. Une application réelle devrait demander l’accord de son utilisateur avant d’accepter une offre non fiable.","result":"La sortie nomme la source proposée, puis affiche la progression du transfert.","troubleshooting":"Si la session signale une erreur, conservez son code exact et consultez [le diagnostic par symptôme](doc:troubleshooting#choose)."},{"title":"Vérifier le fichier reçu","body":"Ouvrez `build/tutorial/received/source/message.txt` et comparez-le au fichier original.","result":"Le texte est identique, l’exemple affiche `done:`, et aucun `.cypsend.part` ou `.cypsend.state` ne reste pour ce fichier terminé.","troubleshooting":"Un dossier conserve son propre nom à destination. Regardez sous `received/source`, et non directement sous `received`."}]}
```

`--limit 4` demande un plafond de 4 Mio/s ; `--streams 2` autorise au plus deux flux de données. Un fichier plus petit qu’un bloc peut utiliser moins de flux. Pour cette petite entrée, la fin du transfert est plus significative que la vitesse instantanée affichée.

## Répéter sans renvoyer les données identiques {#reuse}

Relancez la même commande d’envoi sans modifier les fichiers ni la destination.

**Résultat attendu :** l’exemple indique que le contenu est déjà présent et qu’aucun octet de charge utile fichier n’a été transmis. Le récepteur vérifie encore le contenu existant et confirme la nouvelle tentative ; un nouvel identifiant de transfert est normal.

Si les données sont renvoyées, comparez source et destination, vérifiez que le chemin de destination est inchangé et conservez `skipIdenticalExistingFiles` activé. Réutiliser un fichier terminé identique diffère de la reprise d’un partiel interrompu ; [Reprendre et gérer les erreurs](doc:recovery#partials) explique ce second cas.

## Continuer dans votre application {#next}

Suivez [Envoyer et recevoir](doc:transfers#receive) pour remplacer l’acceptation automatique de l’exemple par le gestionnaire de décision de votre application. Fournissez un backend CyTransport pour les vrais transferts réseau ; mDNS peut trouver un pair, mais ne transporte pas les fichiers et ne l’authentifie pas.
