---
id: overview
title: CyPSend
description: Transférer fichiers et dossiers sur une session CyTransport fournie par l’application.
section: CyPSend
order: 0
sourceRevision: 1
---

## Ce que fournit CyPSend {#purpose}

CyPSend 0.1.0 est une bibliothèque C++20 destinée aux applications qui proposent des fichiers et dossiers à un autre pair. Le récepteur accepte ou refuse l’offre. Le contenu accepté circule par blocs vérifiés individuellement, avec fichiers partiels réutilisables et notifications de progression.

Le namespace public est `cypsend`. Le moteur utilise `cytransport::IPeerSession` et `cytransport::IStream` ; l’application fournit le backend de transport, l’identité authentifiée des pairs et l’interface utilisateur. CyPSend n’établit pas les connexions réseau et ne fournit pas d’interface graphique. Son module optionnel mDNS ouvre des sockets de découverte, sans transporter les fichiers.

## Commencer l’intégration {#start}

1. [Compiler et lier la bibliothèque](doc:installation#build).
2. [Créer un gestionnaire et traiter les offres](doc:transfers#receive).
3. [Envoyer du contenu et suivre la progression](doc:transfers#send).
4. [Gérer les interruptions et la confirmation incertaine](doc:recovery#confirmation).

Le [guide de configuration](doc:configuration#defaults) présente les limites de flux, le débit, la compression et les règles de destination. La [référence publique](doc:reference#manager) explique les principales interfaces.

## Statut de développement et périmètre {#limits}

Cette version est en développement. L’API publique et le protocole peuvent changer entre deux versions mineures. L’exemple fourni utilise CyTransport Loopback, un backend en mémoire. Une application doit fournir un backend réseau distinct pour les transferts LAN, WAN ou sur relais.

Chaque session possède un thread de travail pour les E/S fichiers, le hachage et la compression. L’émetteur lit les sources pour construire le manifeste, puis de nouveau pour envoyer les blocs. La mémoire de réception est bornée par flux ; le manifeste et les bitfields grandissent avec l’inventaire du contenu.

Les dates de modification sont restaurées. Les permissions, attributs étendus et liens symboliques ne sont pas transférés. La découverte est limitée à IPv4. Consultez le [guide de reprise](doc:recovery#partials) avant d’exposer la reprise et l’annulation dans votre application.
