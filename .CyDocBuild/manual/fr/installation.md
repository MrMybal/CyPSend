---
id: installation
title: Compiler et intégrer
description: Compiler CyPSend depuis les sources et consommer ses cibles CMake installées.
section: Bien démarrer
parent: overview
order: 10
previous: overview#start
next: quickstart#goal
kind: guide
sourceRevision: 2
---

## Prérequis {#requirements}

Utilisez CMake 3.24 ou plus récent, un compilateur C++20 et CyTransport 0.1. Sous Windows, la compilation utilise Visual Studio 2022 ; sous Linux, GCC ou Clang conviennent. Un compilateur C est également nécessaire pour BLAKE3 et Zstandard embarqués. Le preset Android optionnel attend Ninja et `ANDROID_NDK_HOME` ; le déploiement sur appareil reste à la charge de l’application. L’intégration macOS n’est pas encore validée.

BLAKE3 1.8.7, Zstandard 1.5.7 et mdns 1.4.3 sont inclus à des révisions figées. CMake ne les télécharge pas. CyTransport reste une dépendance distincte : fournissez ses sources ou un paquet installé.

## Compiler les sources {#build}

Placez les dossiers source `CyPSend` et `CyTransport` côte à côte. Depuis `CyPSend` :

```sh
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DCYPSEND_WITH_ZSTD=ON -DCYPSEND_WITH_MDNS=ON
cmake --build build/release --config Release
cmake --install build/release --config Release --prefix build/install
```

Le chemin de dépendance par défaut est le dossier voisin `CyTransport`. Remplacez-le par `-DCYPSEND_CYTRANSPORT_SOURCE_DIR=/path/to/CyTransport` si votre organisation diffère. Si ces sources sont absentes, CMake utilise `find_package(CyTransport 0.1 CONFIG REQUIRED)` ; fournissez le préfixe d’installation par `CMAKE_PREFIX_PATH`.

Le preset `dev` active tous les modules, exemples et tests, avec les avertissements traités comme des erreurs. Les bibliothèques sont statiques. L’installation comprend les en-têtes publics, paquets CMake, notices et ce manuel complet lorsqu’il est présent dans la distribution source.

**Résultat attendu :** la configuration identifie les sources CyTransport fournies ou le paquet installé ; l’installation crée `include/`, les bibliothèques, les fichiers CMake et `share/doc/CyPSend/Documentation.html` sous le préfixe choisi. Avec Visual Studio sous Windows, conservez `--config Release` ; sous Linux, un générateur à configuration unique utilise `CMAKE_BUILD_TYPE` défini à la configuration.

Pour voir la bibliothèque déplacer de vrais fichiers avant d’intégrer votre backend, suivez le [tutoriel de transfert local](doc:quickstart#goal). Si la configuration échoue, utilisez [le diagnostic des dépendances](doc:troubleshooting#build).

## Consommer le paquet installé {#consume}

```cmake
cmake_minimum_required(VERSION 3.24)
project(MyTransferApp LANGUAGES CXX)
find_package(CyPSend 0.1 CONFIG REQUIRED)
add_executable(MyTransferApp main.cpp)
target_link_libraries(MyTransferApp PRIVATE CyPSend::CyPSend)
```

Configurez le projet consommateur avec `CMAKE_PREFIX_PATH` pointant vers le préfixe d’installation. CyPSend y installe aussi CyTransport lorsque l’intégration utilise ses sources et que l’installation est activée.

| Cible | Contenu |
| --- | --- |
| `CyPSend::Core` | Moteur de transfert et interfaces d’extension ; configurez vous-même le hasher. |
| `CyPSend::Blake3` | Hasher BLAKE3 et sa fabrique ; activé par défaut. |
| `CyPSend::Zstd` | Compression adaptative des blocs ; activez `CYPSEND_WITH_ZSTD`. |
| `CyPSend::LanDiscovery` | Découverte mDNS IPv4 ; activez `CYPSEND_WITH_MDNS`. |
| `CyPSend::CyPSend` | Cœur et tous les modules inclus dans cette compilation. |

Incluez `<CyPSend/CyPSend.hpp>` pour l’API globale. Cet en-tête expose les modules optionnels selon les cibles liées. Poursuivez avec [l’envoi et la réception](doc:transfers#receive).
