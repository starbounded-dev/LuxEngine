# LuxEngine — migration du rendu vers le GPU

Plan du 22 décembre 2026, fondé sur la fusion locale `3c7c4f5e` et les modifications de cette session.
L’état implémenté est décrit dans [.claude/docs/Architecture-LuxEngine.md](../.claude/docs/Architecture-LuxEngine.md).

## Objectif et critères

Réduire le temps de préparation des scènes lourdes en conservant le même rendu dans Scene View,
Game View et le lecteur exporté. Chaque étape doit tenir dans le budget mémoire de la carte testée,
conserver le chemin de repli et passer les captures de référence et les tests d’export.
Les scripts, la logique de jeu, les événements de physique et les décisions qui exigent une réponse
immédiate restent côté CPU. Les changements de branche et les publications sont hors périmètre.

## Point de départ

- `Viewport::BeginImGui` suit les dimensions du panneau pendant le glissement. `SyncSize`
  applique la résolution au relâchement. Les captures qui appellent `SetSize` restent immédiates.
  Le journal du 22 décembre identifie un échec d’allocation de 12 Mio à 1180 × 672.
  Il ne mesure ni le pic exact ni une fuite permanente.
- `SceneRenderer::SubmitRenderScene` conserve les groupes de meshes. Les groupes mobiles
  occupent le début des enregistrements lus par `ShadowMeshCullingPass`. Un cache valide
  permet de ne lancer que cette partie. Les meshes animés par squelette suivent encore les
  listes CPU pour la visibilité. `SkinningPass` calcule déjà leurs sommets sur le GPU.
- `RT_DrawStaticMesh` soumet encore les dessins par groupe. `EditorLayer::CastMousePick`
  fait la sélection CPU au clic et pendant un dépôt de matériau. Le survol passif ne parcourt
  plus les entités. Le consommateur des particules est `SceneRenderer::ParticlesPass`.
- Les travaux de cache des cascades, de correction SSR et de chargement du lecteur figurent
  déjà dans la fusion, notamment `e2fc1771`, `76232f22` et `8f0f7565`.

## Mesures de référence

RTX 4070 Ti, Windows Release, Multi, Benchmark à 1280 × 720 sans VSync. 30 images de chauffe
puis 180 mesurées. Comparaison locale des exécutables avant et après le tri des ombres mobiles.
Les temps par passe sont des moyennes, le temps GPU global est une médiane.

| Objets mobiles | Ombres du soleil avant / après | Tri GPU après | GPU total avant / après |
| --- | --- | --- | --- |
| 256 | 1,674 / 1,659 ms | 0,036 ms | 3,618 / 3,625 ms |
| 500 | 1,645 / 1,662 ms | 0,044 ms | 3,539 / 3,636 ms |
| 256 arrêtés depuis 6 images | 0 / 0 ms | 0 ms | 1,780 / 1,849 ms |

Ces mesures ne démontrent aucun gain global. Une capture à 256 objets a dépassé le seuil
de comparaison (0,1164 %). Les trois répétitions ont produit exactement la référence.
Les captures à 500 objets et après arrêt sont identiques. La capture en mouvement est prise
quand les objets repassent par leur pose initiale. Ajouter une capture à mi-cycle avant
de conclure sur toutes les poses.

## Résultats du deuxième passage

Sur NewSceneSystem, le test de panneau utilise une vraie fenêtre ImGui détachée du dock,
des événements de bouton simulés et le rendu de Scene View. Il impose 20 images de mouvement
puis 40 de stabilisation par redimensionnement. Le path tracer rapide est actif, avec 12 rebonds
et une cible de 4 096 échantillons. Chaque taille stabilisée doit produire des échantillons.

| Redimensionnements | Tailles en pixels | Pic NVIDIA carte entière | Pic Vulkan échantillonné | Pic RAM résidente |
| --- | --- | --- | --- | --- |
| 20 | 1120 × 675 à 1600 × 900 | 5 933 Mio | 3 286 Mio | 1 862 Mio |
| 100 | 1792 × 1080 à 2560 × 1440 | 8 111 Mio | 4 347 Mio | 2 031 Mio |
| 202 | 101 tailles réduites, retour à 1920 × 1080 | 7 301 Mio | 3 699 Mio | 1 982 Mio |
| 400 | 1120 × 675 à 1600 × 900 | 7 448 Mio | 3 296 Mio | 2 018 Mio |

Après les premiers cycles, les grands panneaux reviennent à 3 694 Mio à 1440p et 3 005 Mio
à 900p dans le test long. Les deux derniers quarts du test de 400 ont la même médiane de
RAM résidente (1 982 Mio) et de mémoire privée engagée (5 753 Mio). Les pics incluent le
démarrage et ne sont pas simultanés. Ces essais ne montrent pas de fuite continue.
Un essai séparé en Single avec le path tracer classique a validé 20 changements entre
826 × 504 et la taille du crash, 1180 × 672. Les courbes de mémoire couvrent les quatre
essais Multi uniquement. Pour les rejouer, utiliser un dossier de préférences isolé,
`LUX_GOLDEN_PANEL_CYCLES` égal à la moitié du nombre de changements et, pour les tailles
variables, `LUX_GOLDEN_VARY_PANEL_SIZES=1`. Le journal contient les relevés Vulkan.

Sur Benchmark à mi-mouvement avec 256 objets, la restauration de profondeur prenait 0,740 ms
et le dessin des objets mobiles 0,924 ms. Le moteur compare désormais deux fenêtres de 40
images chronométrées, tri compris. Pour cette scène il a retenu le dessin combiné. La passe
du soleil atteint 0,855 ms et le tri 0,252 ms. La médiane GPU totale passe de 3,629 à 3,074 ms.
Les captures à mi-parcours sont identiques entre les deux chemins et six images après l’arrêt.
Le choix est local au moteur de rendu et repart du cache lors d’un changement de scène.
La vérification finale à 256 objets donne 3,056 ms et celle à 500 objets 3,076 ms
contre 3,539 ms initialement. Les deux comparaisons donnent zéro pixel différent.

Les compteurs de listes de meshes de la capture Release donnent 99 dessins indirects pour
6 935 instances sur Benchmark et 4 pour 145 sur ManyLights. Ils excluent les ombres et les
passes plein écran. Sur LuxBipedWalk, le skinning prend 0,0044 ms et sur ParticlesDemo
la passe de particules prend 0,024 ms. Ces scènes ne représentent ni une foule ni un million
de particules. Il faut changer la charge de travail avant de prioriser ces deux migrations.
Le G-buffer contient déjà le RenderPrimitiveID. Aucun consommateur ne lisait le résultat du
survol passif, donc son calcul a été supprimé. Un futur survol avec surbrillance devra
vérifier la génération de RenderScene au retour d’une lecture asynchrone.

## Étapes indépendantes

1. **Pics mémoire et démarrage.** Les mesures de panneau sont ci-dessus. Il reste à isoler
   les octets de mémoire GPU en attente de libération et à tester le démarrage à cache froid.
   Les octets des captures de lambdas de `GPUDeletionQueue` ne mesurent pas la VRAM.
   Après stabilisation, vérifier le retour au niveau correspondant à la taille finale.
   Tracer séparément les compilations à cache froid et les reconstructions BLAS/TLAS.
   Ne reconstruire que les structures modifiées et garder la fenêtre réactive pendant le chargement.
2. **Ombres mobiles.** Les marqueurs de copie, dessin et tri sont en place. Reproduire
   l’écart initial à 256 objets sur plusieurs lancements à caméra et pose fixes.
   Si la copie domine, tester la restauration des seules régions touchées à l’image précédente
   en incluant les anciennes positions, les sorties du champ et les changements de cascade.
   Si le dessin domine, mesurer les commandes indirectes vides. Objectif expérimental de 0,84 ms
   pour la passe du soleil à 256 objets. Rejeter toute variante laissant une ombre résiduelle.
3. **Scènes représentatives et sélection.** Relever les temps CPU principal, rendu et GPU,
   le nombre de dessins et la mémoire sur une foule animée, un système de particules et
   une scène de meshes variés. Vérifier la présence d’un identifiant stable dans le G-buffer
   avant de faire une lecture asynchrone du pixel survolé. Rejeter les résultats obsolètes
   après changement de scène ou de vue. Conserver les tests CPU pour transparence, icônes et 2D.
   Tester le calcul parallèle des poses indépendantes dans le JobSystem.
4. **Dessins indirects groupés.** Si la soumission limite le débit, vérifier les capacités
   Vulkan et NRI, puis regrouper les buffers de géométrie par format et pipeline. Migrer
   profondeur, G-buffer puis ombres. Conserver le dessin indirect unitaire sur les appareils
   incompatibles. Vérifier les limites de commandes, les matériaux découpés et les miroirs.
5. **Meshes animés.** Produire des volumes conservateurs pour les poses courantes et
   ordonner les écritures de skinning avant le tri. Comparer les animations en bordure de
   frustum et toutes les cascades. Activer le compteur GPU des dessins si disponible.
6. **Particules.** Garder les commandes d’émission dans le paquet de rendu, simuler et
   compacter sur GPU, trier les transparences puis dessiner indirectement. Mesurer jusqu’à
   un million de particules, borner la capacité et documenter la latence du compteur C#.
   Conserver le simulateur CPU déterministe et les tests Play.
7. **Calcul asynchrone.** Relever les dépendances réelles du RenderGraph. Déplacer une
   passe indépendante à la fois et synchroniser au premier consommateur. Exiger un chevauchement
   visible dans la trace et une baisse du temps GPU total avant activation par défaut.
8. **Mesh shaders et 2D.** Comparer le G-buffer par meshlets au chemin indirect sur géométrie
   dense en gardant le tri GPU. Conserver la variante portable. Mesurer séparément les instances
   de sprites et de tuiles en respectant leur ordre et la transparence.

## Contrat d’intégration et vérification

Les mesures de l’étape 3 déterminent les priorités des étapes 4 à 8. Les données de scène
passent par `FrameRenderPacket` et GPUScene. Le thread de rendu possède les soumissions,
les ressources persistantes restent sous `Ref` ou `Scope` et les libérations passent par
`Renderer::SubmitResourceFree`. Déclarer les accès dans le graphe, vérifier les emplacements
globaux des shaders et synchroniser les écritures compute avant les lectures indirectes.
Toute option persistante doit suivre la sérialisation du projet, Game View et l’export.

Pour chaque étape, reconstruire Core, Editor et Lux-Runtime et contrôler leurs dates.
Rejouer chaque mesure trois fois sans compilation concurrente. Comparer les captures avec
`golden_run.py --compare`. Tester aussi `MoveEntities=500` et `MoveEntities=256,MoveStop=6`.
Répéter sous validation en Debug, puis sur AMD et Intel avant de généraliser les résultats.

```powershell
python tests/rendering/golden_run.py --config release --threading multi --scenes Benchmark --options MoveEntities=256 --frame 90 --perf-frames 180 --label moving-256
$env:LUX_TEST_EDITOR = (Resolve-Path bin/Release-windows-x86_64/Editor/Editor.exe).Path
python tests/editor/run_settings_panels.py
python tests/play/run_play.py --config release --policies Single,Multi --export --runtime-config release
```

Le [guide Khronos du dessin indirect](https://docs.vulkan.org/samples/latest/samples/performance/multi_draw_indirect/README.html)
illustre la génération de commandes sur GPU. La [référence du compteur de dessins](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdDrawIndexedIndirectCount.html)
précise les conditions à vérifier avant d’activer cette variante.
