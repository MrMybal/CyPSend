---
id: overview
title: CyPSend
description: Transférer fichiers et dossiers sur une session CyTransport fournie par l’application.
section: Bien démarrer
order: 0
previous: ""
next: installation#build
kind: guide
sourceRevision: 2
---

## Ce que fournit CyPSend {#purpose}

CyPSend 0.1.0 est une bibliothèque C++20 destinée aux applications qui proposent des fichiers et dossiers à un autre pair. Le récepteur accepte ou refuse l’offre. Le contenu accepté circule par blocs vérifiés individuellement, avec fichiers partiels réutilisables et notifications de progression.

Le namespace public est `cypsend`. Le moteur utilise `cytransport::IPeerSession` et `cytransport::IStream` ; l’application fournit le backend de transport, l’identité authentifiée des pairs et l’interface utilisateur. CyPSend n’établit pas les connexions réseau et ne fournit pas d’interface graphique. Son module optionnel mDNS ouvre des sockets de découverte, sans transporter les fichiers.

## Commencer l’intégration {#start}

Choisissez le parcours correspondant à votre objectif :

- **Essayer un transfert local complet :** [compilez la bibliothèque](doc:installation#build), puis suivez le [tutoriel du premier transfert](doc:quickstart#goal).
- **L’intégrer à une application :** [traitez les offres entrantes](doc:transfers#receive), puis [envoyez et suivez la progression](doc:transfers#send).
- **Reprendre ou diagnostiquer un problème :** consultez [les règles de fin et de reprise](doc:recovery#confirmation), ou partez de [votre symptôme](doc:troubleshooting#choose).
- **Retrouver un réglage ou une interface :** utilisez la [configuration](doc:configuration#defaults) ou l’[API publique](doc:reference#manager).

Le [guide de configuration](doc:configuration#defaults) présente les limites de flux, le débit, la compression et les règles de destination. La [référence publique](doc:reference#manager) explique les principales interfaces.

## Comprendre les couches {#layers}

CyPSend décide quand les fichiers sont vérifiés et terminés. CyTransport signale les événements de flux et de connexion ; un backend implémente le vrai réseau. Une confirmation finale peut se perdre alors que le récepteur a déjà finalisé ses fichiers.

```diagram
{"type":"flow","title":"De l’application au réseau","description":"L’application demande un transfert à CyPSend. CyPSend utilise le contrat de flux CyTransport. Un backend distinct implémente ce contrat sur le réseau choisi. Les décisions de fin des fichiers et de reprise restent dans CyPSend.","nodes":[{"id":"application","label":"Application : consentement et interface","x":20,"y":10,"width":300},{"id":"cypsend","label":"CyPSend : fichiers, intégrité et reprise","x":20,"y":140,"width":300},{"id":"cytransport","label":"CyTransport : sessions et flux","x":20,"y":270,"width":300},{"id":"backend","label":"Backend : réseau et authentification","x":20,"y":400,"width":300}],"edges":[{"from":"application","to":"cypsend","label":"Propose le contenu"},{"from":"cypsend","to":"cytransport","label":"Utilise IStream"},{"from":"cytransport","to":"backend","label":"Implémenté par"}]}
```

Le module mDNS optionnel fournit des indications de découverte, indépendamment du backend de transfert. Il n’établit pas la session de transport et ne prouve pas l’identité annoncée par un pair.

## Statut de développement et périmètre {#limits}

Cette version est en développement. L’API publique et le protocole peuvent changer entre deux versions mineures. L’exemple fourni utilise CyTransport Loopback, un backend en mémoire. Une application doit fournir un backend réseau distinct pour les transferts LAN, WAN ou sur relais.

Chaque session possède un thread de travail pour les E/S fichiers, le hachage et la compression. L’émetteur lit les sources pour construire le manifeste, puis de nouveau pour envoyer les blocs. La mémoire de réception est bornée par flux ; le manifeste et les bitfields grandissent avec l’inventaire du contenu.

Les dates de modification sont restaurées. Les permissions, attributs étendus et liens symboliques ne sont pas transférés. La découverte est limitée à IPv4. Consultez le [guide de reprise](doc:recovery#partials) avant d’exposer la reprise et l’annulation dans votre application.
