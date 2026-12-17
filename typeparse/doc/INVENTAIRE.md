# Inventaire pour la mise au propre (5 décembre 2026)

But : rattacher chaque morceau livré (code, patch du noyau, commande, test, chapitre) à
une TIP et à son futur fichier source, avant de découper. Les numéros de ligne sont ceux du
5 décembre ; ils sont approximatifs aux frontières et seront affinés au découpage. **Les
points marqués ❓ sont à trancher ensemble.**

## 0. Décisions (5 décembre, matin)

- **Base** : le tronc Tcl 9.1 (9.1.1) avec le lot TIP 759 (patches 1–8 : TIP 768–775, visées
  9.2 ; branche git `tip-759h-tcl91-user-op`) et le patch 9 (expressions canoniques,
  `::tcl::unsupported::exprtree`, branche fossil `tip-759i-tcl91-exprtree`, appliqué chez
  l'utilisateur ; TIP à créer). Les lots restent séparables.
- **La 764 devient un lot, comme la 759** : quatre TIP qui se lisent et se votent
  séparément, chacune sur la précédente (§ 1).
- **Arbre canonique** : une seule implémentation, dans le noyau, sur la base du patch 9
  (construit depuis l'arbre `OpNode` de `ParseExpr`) ; le bloc à plat (`CETree`) y passe,
  `exprtree` en rend la forme en listes ; l'extension le lit par une fonction interne ;
  `::tcl::expr::parse` de `tclTypes.c` disparaît. À concilier : le nom, `format` et
  `literal`, les noms nus de `is`, la forme `A(k) = v` retirée par le lot. L'utilisateur la
  tient pour une des avancées principales.
- **772** : patch 5 du lot 759 ; nos `expr-tuple`, `parse-expr-tuples` sont à comparer au
  lot (sans doute abandonnés). Nos `tip759-memoire` et `expr-raccourci-en-tete`
  disparaissent (code réécrit dans le lot).
- **`type map`** : la commande dans la TIP Types, son moteur dans la TIP des optimisations.
  **`is`** : dans la TIP Types. **Chemins** : dans la TIP Types (`tclTypePath.c`), le pas
  sur les bits va aux représentations.
- **Fichiers par notion** (proposition de l'utilisateur, § 2) ; d'abord un déplacement sans
  changement de code, une table d'opérations par sorte ensuite, à part.
- **Fuzzers** : en tests déterministes dans la TIP des optimisations, et en outils
  (`tools/fuzz/`) ; dans le noyau, un crochet de test au lieu des variables
  d'environnement.
- **Ordre** : le découpage commence par les annotations (TIP 1) ; puis le portage sur 9.1.
- **Midi** : le nom reste `::tcl::expr::parse` (avec `format`, `literal`) ; le
  `::tcl::unsupported::exprtree` du patch 9 devient ce nom par un patch suivant (le patch 9
  livré ne change pas). `expr-champs-bits` → TIP 2. `tclTypeGeneric.c` reste à part.

## 1. Le lot

Numérotation du 14 décembre (décidée avec l'utilisateur ; avant : 3 Représentations, 4 Procédures typées, O Optimisations, C, code, débogage). La TIP 764 actuelle se scinde en 1 et 2 ; sa partie débogage va en 4, sa vectorisation en 6.

| | TIP | contenu | dépend de |
|---|---|---|---|
| **1** | **Annotations** (préfixe entre accolades généralisé ; brouillon `doc/TIP-annotations.md`, 17 décembre) | la syntaxe `{…}mot`, le jeton, l'expiration avec la commande (piste B) ; l'objet annoté (invisible pour les chaînes, lu sans perte par les conversions du noyau) ; les annotations locales (posées sur la valeur, sans type) ; les **notes** (texte, arbre, `note`, `annotate`, `annotated`, propagation à toute profondeur) ; le détecteur de pertes ; l'**API de la forêt** et l'enveloppe d'annotation (§ 7) | — |
| **2** | **Types et chemins** | le langage des types (produits, sommes, collections, prédicats, paramétrés, familles, conversions, cast, étiquettes, membres `/m`) ; `type def/alias/convert/get/match/include/canonic/parse/deref/forget/repeat/debug/map` ; variables typées et contrats ; `set` typé, déclarations compilées ; **chemins** et sauts `<…>` ; `is` ; collections typées (éléments qui sortent typés) ; lecture de champs dans `expr` (sémantique) ; liens `type var` | 1 |
| **3** | **Procédures typées** (arguments produits) | signatures `{T}a; {T}b`, retour typé, options et drapeaux, variadiques, liens et défauts calculés, dépliage ; `apply` typé, lambdas ; méthodes et créateurs TclOO typés ; l'appel réifié `type call` | 2 |
| **4** | **Débogage par notes d'instrument** (+ proto-types ; à écrire) | les notes `{@nom}` et leurs arbres, `type debug` (trace, pas à pas, `when`, `next`, console Tk, `hook`), les proto-types (`type debug notes`, `type debug report` : des notes aux types). Sort de la 764 (« Debugging with notes ») quand le brouillon existera ; ne dépend que des notes. L'exemple `bulletin` y montre les étapes « observer, nommer » ; la TIP C les étapes « typer, descendre en C » | 1 (2 pour les proto-types) |
| **5** | **Représentations** (compactes et binaires) | cases compactes (`{-compact}`, listes de taille fixe, vues, fenêtres, formes) ; types binaires (dispositions, boutisme, alignement, tailles dynamiques, liens `*(origine,repr).T`, référentiels, `-linkdepth`, `-dedupe`, `chan binary`) ; `bitarray`, `popcount`, `bitlen` ; codec C (`type c export` et `abi` passent en 8) | 2 |
| **6** | **Vectorisation** (+ ligne droite ; `doc/tip-vectorisation.md`, à étendre) | boucles vectorisées, ligne droite, développement des procédures, graphe de forme, graphe des corps de `lmap`, plis de `foreach`, boucles imbriquées, moteur de `type map`, instructions spécialisées, profils | 2, 3, 5 pour les cases, lot 759 |
| **7** | **Le code comme valeur typée** (brouillon `doc/TIP-code.md`) | types réservés `command` (`/l`, `/s`, `/words`, `/e`), `script`, `expr` (arbre, prédicats de chemin, type constant), `words`, famille `verb(signature, retour)` ; `call`, `::tcl::verb::call` ; évaluation par la source gardée (nœud Source, TIP 280, NR) ; patchs `tete-liste`, `expr-eval`, `eval-un-test`. Points ouverts dans le brouillon | 2, 3 |
| **8** | **C : cproc, ffi, export des verbes** (à écrire) | `type {c!}export` d'un `verb(signature, retour)` : pas un pointeur de fonction (un verbe n'est pas une adresse de code) mais une structure `{Tcl_Interp *, Tcl_Obj *préfixe}` et une fonction d'appel typée (`comparateur_call(f, a, b, &res)` : complète le préfixe, `Tcl_EvalObjv`, lit le retour dans son type ; le contrat de l'appel écrit côté C ; comme `critcl::callback`) ; le sens inverse, une fonction C enregistrée comme commande aux arguments typés (comme `critcl::cproc`), qu'un verbe vise et vérifie à l'entrée comme une procédure typée ; une FFI. À trancher : un `int` sans taille dans une signature exportée (refus, comme au § 14.2, ou `Tcl_WideInt`)  ; `type c export`, `abi` (venus de 5) | 3, 5, 7 |
| — | **Expressions canoniques** (lot 759, patch 9) | l'arbre canonique (bloc à plat, forme en listes) | lot 759 |

Cas limites tranchés : déclarations compilées (`X is T = v`) → 2 ; opérations
spécialisées et `$a(x)` lu comme nombre dans `expr` → 2 pour la sémantique, 6 pour les
instructions rapides ; annotations locales → 1 ; éléments typés qui sortent d'une
collection → 2 (en 1, le mécanisme général : une annotation suit la valeur).

## 2. Les fichiers

### TIP 1 — Annotations

| futur fichier | vient de |
|---|---|
| `tclAnnotObj.c` (réduit) | `tclAnnotObj.c` : utilitaires (27–65) ; type d'objet `annotated` (228–347) ; état {T, N} (348–826, sans ce qui touche au type résolu) ; listes d'un élément et détecteur de pertes (827–1220) ; déballage pour les conversions du noyau (3280–3471, `EffectiveKind` passe par l'interface) ; annotation à l'exécution (3472–3568) ; intégration au noyau (4762–4832) ; piste B, expiration (4833–5570) |
| `tclAnnotNotes.c` | `tclAnnotObj.c` : syntaxe des notes (5571–6205) ; notes arborescentes, `note`, `annotate`, `annotated` (6206–6738) ; `tclTypes.c` : texte canonique des notes (≈ 25 440–25 520) |
| `tclAnnot.h` | l'API publique du § 7 (la part annotation de `tclAnnotatedApi.h`) |
| (le résolveur) | `tclAnnotObj.c` 3569–4761 (`ClassifyAnnot`, `TclAnnotTypeOf`, étiquettes en attente, `TclAnnotSettle`) : **se partage** — le cadre (classer un texte, empiler, régler au constructeur) reste en 1, ce qui reconnaît et règle un *type* passe en 2 (il produit l'enveloppe de type) |

### TIP 2 — Types

| futur fichier | vient de |
|---|---|
| `tclTypes.c` (tronc) | registre et interning (1–1 125), constructeurs anonymes, inclusion, validation (1 126–2 114), défauts, résolution des noms, tri des variantes (3 381–4 289), initialisation |
| `tclTypeRegisterOps.c` | `tclAnnotObj.c` 10 045–10 210 (spécialisations intégrées) ; `tclTypes.c` ≈ 4 650–4 820 (`Ext*`, l'entrée des bibliothèques externes, `tclTypesOps.h`) |
| `tclTypeFamily.c` | cast, conversions, règles de famille (`tclTypes.c` 4 290–5 749) ; `tclTypeGeneric.c` (types paramétrés) reste à part |
| `tclTypeSum.c`, `tclTypeProduct.c` | les fonctions propres aux sommes et aux produits (relevées au découpage dans les régions ci-dessus ; d'abord déplacées, la table d'opérations ensuite) |
| `tclTypeCollections.c` | `tclAnnotObj.c` : type d'objet `typeref` (66–227) ; éléments typés d'une liste annotée, listes abstraites des valeurs typées (1221–2586) ; normalisation, fabrication des valeurs typées (2587–3279) ; étiquettes (7219–7312) |
| `tclTypeCmd.c` | commande `type` : def, alias, convert (6 684–7 244), options, `match` (9 690–10 869), `deref` (6 493–6 683), `forget`, `canonic`/`parse` (25 160–25 440), `repeat` (23 327–23 483), prédicats `T((…))` (la sémantique), `debug` (`tclAnnotObj.c` 6739–7218) |
| `tclTypeCompile.c` | `is`, `declare`, déclarations compilées (23 484–24 729) ; ce que le compilateur et `expr` lisent des types |
| `tclTypedVar.c`, `tclTypePath.c`, `tclTypeParse.c`, `tclVarRef.c` | tels quels (sans le pas sur les bits) |

### TIP 5 — Représentations

| futur fichier | vient de |
|---|---|
| `tclTypeCompact.c` | `tclAnnotObj.c` 7313–10 044 (cases, disposition, tampon, vues d'éléments, vues, chemins dans les cases, interface) |
| `tclTypeBinary.c` | `tclTypes.c` : `bitarray`, `popcount`, `bitlen` (2 115–3 380) ; `type c export` (5 750–6 492) ; tailles, dispositions, codec C (7 245–9 689) ; `abi` (24 730–24 900) ; `tclTypePath.c` : le pas sur les bits |

Piste (12 décembre, note TIP 1 § 3.9) : les dispositions d'une liste de produits comme
décoration du type, `list(soa)`, `list($n,aosoa(512)).point` (`aos` aujourd'hui) ; égales
au type nu pour `type eq`, noms réservés, recopie d'une disposition à l'autre.

### TIP 3 — Procédures typées

| futur fichier | vient de |
|---|---|
| `tclTypeProc.c` | `tclTypes.c` 25 062–28 550 (signatures, options, dépliage, retours, champs, `TclTypedProcBind`), et la fin du fichier (34 415–34 953 : `ResetReturn`, `SigRecord`, exclusions) |

### TIP 6 — Vectorisation, et expressions canoniques

| futur fichier | vient de |
|---|---|
| `tclTypeMap.c` | `tclTypes.c` 10 870–18 108 (lecteur `MProg`, évaluation, programmes en colonnes, prédicats numériques, profil des types, moteur de `type map`, voie des tuples, relevés) ; la commande elle-même relève de 2 |
| `tclTypeVectorize.c` | `tclTypes.c` 18 110–23 325 (registre des voies, voie des corps, profils, indices affines, imbriquées, `for` compté, `storage`, `vecfor`, `vecloop`) |
| `tclTypeStraight.c` | `tclTypes.c` 28 552–31 340 et 31 722–34 413 (ligne droite, graphe de forme, voies `procs` et `graph`, plis) |
| (noyau, patch 9) | `tclTypes.c` 11 003–11 462 et 31 341–31 720 (arbre canonique) |

En-têtes : `tclTypesInt.h` reste l'interne des types ; un en-tête interne du découpage
déclare ce qui traverse les fichiers (`MODULE_SCOPE`). Un outil d'analyse (local) relève,
pour chaque définition, ce qu'elle utilise : il produit la liste exacte de ce qui devient
partagé. Il couvre maintenant les sept fichiers (tclTypes.c : 979 définitions ;
tclAnnotObj.c : 484), sans ligne orpheline.

## 3. Les patches du noyau (104 : 69 dans `ORDRE.txt`, 35 de base)

### Les 69 de `ORDRE.txt`

| TIP | patches |
|---|---|
| **1** | `jeton-annot-2048`, `annotation-avant-fermant`, `piste-b-expiration`, `annot-fallthrough`, `notes-substitution`, `annot-conversions`, `donnees-interp`, `eias-string-is`, `compact-conversions` (le contenu d'une valeur annotée n'est jamais modifié en place), `types-binaires-annotations-locales`, `types-binaires-set-annotation-locale`, `types-binaires-notes`, `set-nom-substitue` (un nom substitué qui porte des notes ou un type), `tests-syntaxe` (la suite du noyau et `{…}mot`) |
| **2** | `types-binaires-notes-typeget`, `types-binaires-cast-constructeur`, `types-binaires-convert-famille`, `types-chemins-construction`, `types-chemins-depliage`, `index-chemins-noyau`, `types-chemins-atomes`, `types-produit-etiquettes`, `contrat-par-nom`, `elements-atomiques`, `cast-collection`, `chemins-modification`, `lset-reference`, `boucles-typees`, `expr-nombres-types`, `expr-declaration-champs`, `expr-champs-bits`, `set-type-local-compile`, `cast-immediat-etiquettes`, `execute-lecture-typee`, `expr-fonctions-champs`, `fonctions-conversion`, `comparaison-annotee-grands-entiers`, `lappend-liste-typee`, `membres-barre`, `is-affectation`, `is-tuple`, `collections-typees` |
| **3** | `types-binaires-linkdepth`, `types-binaires-referentiel`, `types-binaires-taille-dynamique`, `types-binaires-type-binary-annote`, `types-binaires-nom-type-binary`, `types-binaires-codec-c`, `types-binaires-codec-c-decode` |
| **4** | `procedures-typees`, `procs-typees`, `procs-typees-locales`, `retour-etiquette`, `apply-type`, `oo-methodes-typees`, `procs-typees-createurs` |
| **O** | `champ-indexe-specialise`, `foreach-cases-sur-place`, `boucles-vectorisables`, `boucles-vectorisables-compilees`, `expr-profil`, `procs-ligne-droite`, `for-compte-vectorise`, `procs-avant-liaison`, `procs-graphe-forme` |
| lot 759 | `tip759-memoire`, `expr-raccourci-en-tete` (disparaissent) ; `expr-tuple`, `parse-expr-tuples` (comparés au patch 5 du lot) |

### Les 35 patches de base (hors `ORDRE.txt`, appliqués à la main selon `noyau/LISEZMOI.md`)

| sort | patches |
|---|---|
| **à scinder** entre 1, 2 et 3 | `integration-noyau-tip759` (jeton `TCL_TOKEN_ANNOT` et analyseur → 1 ; variables typées dans `tclVar.c`, `tclNamesp.c` → 2 ; compilation, `tclExecute.c` → selon le hunk ; `Makefile.in` → construction) |
| **1** | `conversions-annotees` (`TclAnnotUnwrap` dans les conversions), `listes-abstraites`, `lindex-abstrait`, `foreach-abstrait` (l'objet annoté vu comme liste abstraite) |
| **2** | `variables-boucle` |
| **3** | `bitarray` (sa part `tclCompExpr.c`) |
| **4** | `valeurs-en-procedure` |
| construction | `windows-mingw` (à refaire avec les nouveaux fichiers, comme `Makefile.in`) |
| lot 759 | `tip759-is`, `tip759-lassign`, `tip759-fonctions`, `tip759-affectation-typee` : remplacés par le lot |
| abandonnés | `integration-noyau` (visait core-9-0-branch, remplacé par sa variante -tip759) ; `ESSAI-type-dormant` (essai) |
| déjà fondus dans les sources | 20 patches qui ne touchent que les fichiers de l'extension, livrés entiers depuis : `atomique-profond`, `avertissements`, `avertissements-hashkey`, `avertissements-shadow`, `deref-complet`, `elements-types`, `list-any`, `liste-string`, `produit-ambigu`, `produit-champ`, `produit-optionnel`, `somme-balisee`, `type-deref`, `type-get`, `types-binaires`, `types-binaires-v3`, `types-binaires-niveau2`, `types-binaires-lien`, `types-binaires-lien-cumule`, `types-binaires-somme-choisie` (et la part extension de `bitarray`) — à retirer de la livraison |

Les patches livrés ne changent pas ; chaque TIP aura sa série propre (`noyau/<tip>/ORDRE.txt`),
refaite sur 9.1 + lot 759 et vérifiée en l'appliquant sur un arbre neuf.

## 4. Les commandes

| commande | TIP |
|---|---|
| `annotate`, `annotated`, `note`, `::tcl::unsupported::{annotlost,annotlocal,content}` | 1 |
| `type …` (sauf `binary`, `c`), `::tcl::mathop::is`, `::tcl::unsupported::{isvalue,declare,typesversion}` | 2 |
| `type binary`, `chan binary`, `type c export`, `::tcl::mathfunc::{popcount,bitlen}`, `::tcl::unsupported::{abi,compact}` | 3 |
| `type call`, `type proc` | 4 |
| `::tcl::unsupported::{mapreport,exprprofile,scriptprofile,pathprofile,typeprofile,storage,straight,vecfor,vecloop,veclast}` | O |
| `::tcl::expr::{parse,format,literal}` | expressions canoniques (le nom reste ; `exprtree` du patch 9 le prend) |

## 5. Les tests (`tests_tclsh` : 168 scripts, 152 avec leur sortie de référence)

| TIP | tests |
|---|---|
| **1** (12) | t6, t11, t45, t47, t48, t56, t61, t93, t108, t143, t146, t147 |
| **2** (85) | t1, t2, t4, t5, t9, t10, t14–t20, t22–t25, t28–t31, t36–t40, t49, t50, t52–t55, t57–t60, t62–t68, t75, t76, t79, t80, t82, t83, t88, t89, t91, t92, t94, t95, t99–t101, t103, t109–t115, t117, t118, t121, t124, t127, t128, t131, t133, t134, t137–t142, t144, t145, t148, t154 |
| **3** (27) | t26, t27, t32–t35, t41–t44, t46, t51, t69–t72, t74, t77, t78, t81, t84–t86, t90, t122, t123, t126 |
| **4** (11) | t21, t73, t96–t98, t102, t104–t107, t116 |
| **O** (28) | t119, t120, t125, t129, t130, t132, t136, t149–t153, t155–t166, t168–t171 |
| lot 759 (5) | t12, t13, t87, t135 (tuples : à revoir sur le patch 5), t167 (expressions canoniques) |

Les tests de `type map` (t121, t127, t128, t134) vont avec la commande (2) ; ceux qui
mesurent son moteur (t125, t136) avec O. Les tests du noyau (`tests/*.test`) suivent leur
patch.

## 6. La documentation

| aujourd'hui | devient |
|---|---|
| `doc/764.md` | se scinde en quatre TIP (1 à 4) ; mise à jour v16 → v18n |
| `doc/tip-vectorisation.md` | la TIP 6 (à étendre : ligne droite, graphes, plis) |
| `doc/TIP-code.md` | la TIP 7 (brouillon du 14 décembre) |
| `MANUEL.md` (1 930 lignes) | découpé : annotations et notes (1), types et chemins (2), représentations (3), procédures (4), performances (O) |
| `MANUAL.*.md`, `doc/ANNOTATIONS.*`, `TUTORI*` | `ANNOTATIONS.*` → 1, le reste → 2 ; traductions à régénérer après le découpage |
| `doc/CONCEPTION-*`, `PISTES-*`, `DIAGNOSTIC-*`, `CARTOGRAPHIE-EIAS` | notes de travail, rattachées à leur TIP (`PISTES-annotations-locales`, `CARTOGRAPHIE-EIAS` → 1 ; `PISTES-composition` → 6, à reprendre au moment des optimisations ; `PISTES-constructeur` → 2) |
| `REPRISE.md` | reste le journal ; une section par TIP |

## 7. L'interface de la TIP 1 (5 décembre, midi)

**L'annotation est une option portée par un objet.** Elle ne prend pas de place dans `objv` :
une commande reçoit des options en plus sans changer d'arité. Une commande qui l'ignore voit
le mot nu (EIAS) ; une commande qui la connaît la lit. `set {int}x 3` n'est qu'un cas :
`set` lit l'option de son premier argument, et la TIP 2 dit ce qu'elle veut dire pour une
variable. La TIP 1 ne sait rien des types.

**Une annotation est une forêt** : un ensemble de chemins (trié pour l'affichage, sans
ordre), chaque feuille avec ou sans valeur. Le modèle est celui des notes v18i : `,`
sépare des sœurs, `.` descend, `(…)` groupe, `=` donne une valeur, `"…"` cite (une clé qui
contient `.` s'écrit entre guillemets). Ajouter un chemin existant remplace sa valeur.
`{int}x` est une forêt d'une feuille.

**Sa nature** : *option de mot* (écrite `{…}mot` ou posée par `annotate`, elle expire avec la
commande, piste B) ou *note* (une donnée qui suit la valeur). L'origine (écrite ou calculée)
reste interne : le compilateur et les diagnostics la connaissent, l'API ne l'expose pas.

**Les listes transportent les annotations** (garantie des listes canoniques) : chaque élément
garde les siennes à toute profondeur ; l'annotation d'une liste reste sur la liste, `lindex`
rend l'élément tel qu'il a été rangé. La garantie s'arrête où une liste est refaite depuis sa
chaîne (limite EIAS ; le détecteur de pertes la signale).

### Deux enveloppes

| | enveloppe | contenu | TIP |
|---|---|---|---|
| annotation | `annotated` : (V, forêt, nature) | ce qui n'est pas résolu : option de mot, notes | 1 |
| type | `typed` : (V, T résolu) | le type réglé, ses procédures de liste (validation à l'écriture, éléments typés) | 2 |

- Ordre fixe : **l'annotation dehors, le type dedans** : `Annot(Typé(V))`, jamais l'inverse ;
  les fabriques normalisent.
- Brut = annotation, résolu = type : `set {int}x 3` lit la forêt de l'option et produit
  `Typé(3)`. Le T résolu est le cache de cette lecture.
- Les listes abstraites font la jonction : l'enveloppe d'annotation passe `lindex`, `lset`…
  à son contenu ; s'il est typé, l'enveloppe de type valide.
- Coût : une seconde enveloppe pour les seules valeurs à la fois typées et annotées. Le
  déballage (`TclAnnotUnwrap`, `VAR_TYPED`, cases compactes) regarde sous l'annotation.
- Aujourd'hui une seule enveloppe range V et `ptr2` = T seul ou `{T, N}` ; environ 150
  endroits la testent (69 `tclAnnotObj.c`, 53 `tclTypes.c`, 14 `tclTypedVar.c`, 10
  `tclTypePath.c`, 6 dans le noyau). Au découpage, ils passent derrière trois accesseurs
  (annotation, type, contenu) ; la séparation des enveloppes est une étape à part, ensuite.

### Les formes et l'enveloppe transparente (5 décembre, nuit)

Quatre formes : `V` ; `Typé(V)` (le cas courant : valeur d'une variable typée, élément
d'une liste typée, argument typé) ; `Annot(V)` ; `Annot(Typé(V))`. L'enveloppe
d'annotation n'existe que s'il y a quelque chose à annoter ; l'enveloppe de type ne
contient jamais d'annotation : son contenu est V, des cases, ou — pour la charge d'une
somme qui est elle-même une valeur d'une somme — une valeur typée :
`mesure/some/celsius` est `Typé_mesure(Typé_temp/celsius(V))` (relevé du 6 décembre :
19 cas, t140 et t94 ; aucune annotation sous un typé). Une chaîne d'étiquettes
`{/some/celsius}` ne laisse pas de reste en attente : elle est résolue d'un coup
(`SettleLabelChain`, `TclTypeMember`), et la charge reçoit son propre type à la
validation. L'ordre
`Annot(Typé(V))` est retenu contre `Typé(Annot(V))` : l'option expire dehors sans toucher
l'objet typé (partagé), la TIP 1 ignore les types, le contenu d'un typé est toujours nu
(chemins rapides, cases).

**Enveloppe transparente** (TIP 1) : un objet dont la valeur est celle de son contenu et
qui lui délègue ce qu'il ne traite pas. L'annotation en est la première, l'objet typé la
seconde ; d'autres sont possibles (unités, provenance). La chaîne est celle du contenu ;
les opérations de liste passent par les listes abstraites ; les conversions du noyau
descendent d'enveloppe en enveloppe ; une enveloppe peut refuser un usage (règles
strictes du type). Dans le noyau, une version 3 de `Tcl_ObjType` (le champ `version` est
la taille de la structure, comme pour V2) :

    Tcl_ObjTypeContentProc    *contentProc;     /* contenu pour l'usage want ; peut refuser */
    Tcl_ObjTypeSetContentProc *setContentProc;  /* remplace le contenu ; peut refuser */

`want` : nombre, entier, double, booléen, liste, dict, chaîne, ou « cache » (l'objet qui
doit porter une représentation interne). Le noyau descend par
`while ((proc = TclObjTypeHasProc(o, contentProc)))` là où sont aujourd'hui
`TCL_ANNOT_UNWRAP` et `TCL_ANNOT_CONV` ; `setContentProc` sert aux dictionnaires (pas de
dictionnaire abstrait ; aujourd'hui `TclAnnotSetContent`). En extension sur 9.1 : un
registre des types d'enveloppe, mêmes points d'appel.

### L'API C

    /* Test et lecture */
    int      Tcl_IsAnnotated(Tcl_Obj *objPtr);
    int      Tcl_GetAnnotationKind(Tcl_Obj *objPtr);     /* TCL_ANNOT_NONE, _OPTION, _NOTE */
    Tcl_Obj *Tcl_GetAnnotatedValue(Tcl_Obj *objPtr);     /* le mot nu */
    Tcl_Obj *Tcl_GetAnnotation(Tcl_Obj *objPtr);         /* la forêt, forme texte ; NULL si aucune */
    int      Tcl_AnnotationHas(Tcl_Obj *objPtr, Tcl_Size keyc, Tcl_Obj *const keyv[]);
    int      Tcl_AnnotationGet(Tcl_Interp *interp, Tcl_Obj *objPtr,
                 Tcl_Size keyc, Tcl_Obj *const keyv[], Tcl_Obj **resultPtr); /* branche ou valeur */
    int      Tcl_AnnotationGetLeaves(Tcl_Interp *interp, Tcl_Obj *objPtr,
                 Tcl_Obj **leavesPtr);                    /* {chemin aValeur valeur} ... */
    int      Tcl_GetAnnotationFromObj(Tcl_Interp *interp, Tcl_Obj *objPtr,
                 const char *const *table, const char *msg, int flags, int *indexPtr);
                                                         /* une racine lue comme option */

    /* Écriture : sur place, sur un objet non partagé (à confirmer à l'usage) */
    Tcl_Obj *Tcl_NewAnnotatedObj(Tcl_Obj *valuePtr, Tcl_Obj *forestPtr, int kind);
    int      Tcl_SetAnnotation(Tcl_Interp *interp, Tcl_Obj *objPtr,
                 Tcl_Obj *forestPtr, int kind);           /* remplace ; NULL l'ôte */
    int      Tcl_LappendAnnotation(Tcl_Interp *interp, Tcl_Obj *objPtr,
                 Tcl_Obj *forestPtr);                     /* ajoute des feuilles (note add) */
    int      Tcl_AnnotationPut(Tcl_Interp *interp, Tcl_Obj *objPtr,
                 Tcl_Size keyc, Tcl_Obj *const keyv[], Tcl_Obj *valuePtr);
                                                         /* une feuille ; NULL = sans valeur */
    int      Tcl_AnnotationRemove(Tcl_Interp *interp, Tcl_Obj *objPtr,
                 Tcl_Size keyc, Tcl_Obj *const keyv[]);   /* une branche */
    int      Tcl_AnnotationMerge(Tcl_Interp *interp, Tcl_Obj *objPtr,
                 Tcl_Obj *parentPtr);                     /* héritage (note merge) */

Les chemins C sont des listes de clés (comme `Tcl_DictObjGetKeyList`). Écrire sur une valeur
nue la rend annotée sur place sans changer sa chaîne. Les commandes Tcl (`note set/add/
delete/has/get/dict/merge`, `annotate`, `annotated`) restent fonctionnelles et s'écrivent
sur cette API. `tclAnnotatedApi.h` (aujourd'hui centré sur le type) se scinde : cette API en
TIP 1, `Tcl_AnnotatedGetType`/`Create`/`Cells` en TIP 2 et 5.

### Les annotations sur les valeurs reçues (6 décembre, matin)

Constat du relevé (tests et exemples) : on avait cherché une règle générale pour tous les
`set`, d'où des syntaxes qui disent elles-mêmes ce qu'elles sont (`{champ:}`, `{/v}`,
`{P/f}`, `{T@notes}`). Le sens d'une annotation sur une valeur dépend en fait du
**receveur** : contrat de la variable, paramètres d'une proc (un produit), type de retour,
constructeur. Décidé :

- **`{/nom}`** nomme une partie du receveur (champ, variante, paramètre) ; le `/` est gardé
  pour son côté visuel.
- **`{X}`** est interprété par le contrat du receveur : nominal converti ou vérifié sous un
  scalaire, élément typé sous `any`, confirmation sous une liste de produits ; un nom
  inconnu est une note.
- **Sans contrat**, `{X}` est toujours une note, même quand X est un nom de type (fin du
  « cast » par `set`). À surveiller.
- **`{list}`** sans paramètre est `list<any>` : ses éléments peuvent être typés ou annotés.
- **Sections.** Un préfixe est une tête lue par le receveur, suivie de sections ouvertes
  chacune par un groupe d'accolades au premier niveau : `{T{ }couleur=rouge}`,
  `{T{notes}couleur=rouge{genre}…}`. Un groupe blanc (`{}`, `{ }`, `{\n}`, `{\r\n}`…)
  ouvre les notes ; un nom ouvre la section de ce genre (aujourd'hui seulement `notes` ;
  un nom inconnu est refusé). `{{ }mm}` est une note sûre, jamais lue comme un type.
  Pas de collision : dans un type, une accolade après un opérande est une erreur ; dans
  les notes, les accolades ne servent pas (on cite par guillemets). Écartées :
  `{{int}color=red}` et `{{color=red}int}` (déjà des champs de produit), `{color=red{int}}`
  (ordre inversé, frontière invisible quand il n'y a qu'une partie).
- **Blancs dans les notes** : espaces, tabulations, sauts de ligne sont ignorés autour des
  jetons hors guillemets (ils étaient toujours une erreur). Forme canonique sur une ligne.
- **Retirés** : `{T@notes}`, `{P/f}` sur les valeurs, `{f:}`.
- **Genres de métadonnées (plus tard, TIP 1).** Un genre diffère des notes par qui le lit,
  sa durée de vie, son effet, sa grammaire ou ce qu'il devient quand la valeur est
  modifiée. Pistes : `repr` (TIP 5), `opt` (options de mot), `trace` (la note
  d'instrument `{@nom}`), genres d'extension (`geo`, `tk`…). Rangement : la forêt, les
  genres en racines. Registre `Tcl_RegisterAnnotationKind` ; unifier avec la sorte
  option/note de l'API.
- **Sans contrat, l'ambiguïté est refusée (midi).** `{X}` avec X type connu : erreur
  « ambiguous: write {X{}} for the type, {{}X} for a note ». `{X{}}` : un type explicite
  (validé, jamais converti ; posé à la lecture du mot pour `{X{}}$v`, au rangement pour un
  littéral) ; un X inconnu y est une erreur. Un texte qui n'est pas un type mais se lit en
  notes (`{b=1}x`) est une note. Piste notée : le genre `to`, `{fahrenheit{to}celsius}$T`
  = `type cast celsius {fahrenheit{}}$T` (premier candidat du registre des genres).

**Fait (6 décembre, après-midi).** `TclAnnotSections` (`tclAnnotNotes.c`) coupe un préfixe ;
les mots annotés (littéraux par `TclNewRawAnnotation`, substitués par `TclAnnotateValue`)
posent les notes en données et gardent la tête en attente ; un littéral à sections porte la
marque des données (type explicite). `type canonic`/`type parse` écrivent et lisent
`{T{ }notes}` (plus de `%XX` : une note qui ne se relit pas est citée). Messages pour les
formes retirées. `list` = `list<any>` (une liste typée reçue s'y déplie). Tests : 18 sorties
réécrites (t110, t111, t113, t139, t143, t146, t147, t148, t18, t24, t25, t45, t47, t49, t55,
t65, t82, t92, t93), scripts passés à la forme nouvelle ; exemple `signatures/lambdas.tcl`.
Aucun fichier du noyau touché.

## 8. Ordre du découpage

Fait (5 décembre, après-midi) : `tclAnnotNotes.c` (1 133 lignes : v18h et v18i) sort de
`tclAnnotObj.c` ; `tclAnnotInt.h` déclare les 20 fonctions et données qui traversent (les
statiques reçoivent un nom préfixé `TclAnnot…`, `tclAnnotatedObjType`). Patch
`decoupage-annotations` (+ `-win`). Tests 152/152, fuzzers sans écart, valgrind propre sur
les tests des notes.

Fait (5 décembre, soir) : `tclTypeCompact.c` (2 758 lignes : types d'objet des cases, disposition,
tampon, vues, chemins gardés, interface) sort de `tclAnnotObj.c`, qui passe de 10 211 à
6 220 lignes. `tclAnnotInt.h` déclare 37 fonctions et données partagées et les types des
cases ; `SELF_TLS` y passe. Patch `decoupage-cases` (+ `-win`). L'outil garde maintenant
l'espacement d'origine. Vérifié : 152 tests, fuzzers (fzmap, fzgraph, fznest2, fzfold,
fzsl2) sans écart, valgrind sur les tests des cases et des notes.

Révisé : hors de `tclAnnotObj.c`, l'enveloppe se lit déjà par `TclIsAnnotated` et
`TclAnnotInfo` ; les accès bruts (`ptr1`/`ptr2`, ≈ 180) sont dans `tclAnnotObj.c` et
mêlent plusieurs types d'objet. Les accesseurs se feront donc avec la séparation des
enveloppes (étape 8), pas avant les déplacements.

Fait (5 décembre, soir) : `tclTypeCollections.c` (1 912 lignes) et `tclTypeRegisterOps.c`
(180 lignes) sortent de `tclAnnotObj.c`, qui garde 4 115 lignes : l'objet annoté, l'état
{T, N}, le détecteur de pertes, le déballage, le résolveur, la piste B, `type debug`.
`TclAnnotIsTypeRef` et `TclAnnotSplitT` passent en ligne dans `tclAnnotInt.h` (sinon +2 %
d'instructions sur un `foreach` de liste de produits typés ; mesuré ensuite : +0,05 %).
Vérifié : 152 tests, fuzzers, valgrind ; mesures avant/après dans le bruit.

Fait (5 décembre, soir) : `tclTypes.c` (34 953 lignes) se découpe en `tclTypeBinary.c`
(3 911 : bitarray, `type c export`, tailles et codec C, `type binary`, abi),
`tclTypeProc.c` (3 977), `tclTypeMap.c` (6 614), `tclTypeVectorize.c` (5 171),
`tclTypeStraight.c` (5 469) et `tclTypeExprTree.c` (825 : le bloc `CETree` et
`::tcl::expr::parse/format/literal`, à part pour passer ensuite dans le patch 9) ;
`tclTypes.c` garde 8 665 lignes (TIP 2). `tclTypesLocal.h` : 42 types et macros, 114
fonctions et données ; 89 statiques renommés `TclType…` ; le tableau anonyme des fonctions
de `type map` reçoit un nom de type (`MapFuncDesc`). Vérifié : 152 tests, cinq fuzzers,
valgrind sur douze tests, tests du cœur (proc*, for, foreach, lmap, compile, expr, apply,
oo : 3 096, 0 échec) ; instructions sur huit tests des optimisations : de +0,01 % à
+0,14 %. Reste dans `tclTypePath.c` : le pas sur les bits (pour `tclTypeBinary.c`).

Fait (5 décembre, soir) : le reste de `tclTypes.c` par notion, fonction par fonction :
`tclTypeAlgebraic.c` (1 565 lignes : sommes et produits ensemble — l'utilisateur, « mettre
ensemble somme et produit », et le nom), `tclTypeFamily.c` (1 454 : cast, conversions,
familles, entrée des bibliothèques externes), `tclTypeCmd.c` (2 333 : la commande `type`),
`tclTypeCompile.c` (660 : `is`, `declare`, déclarations compilées, tuples). `tclTypes.c`
garde 2 708 lignes : registre, espaces de noms, interning, constructeurs anonymes,
inclusion et validation génériques, résolution, initialisation. 25 statiques de plus
renommés. Vérifié : 152 tests, cinq fuzzers, valgrind sur douze tests, tests du cœur
(3 451, 0 échec) ; instructions : +0,07 % sur les tests des sommes et des produits (un
coût fixe au démarrage, ~25 000 instructions).


1. Valider cet inventaire (§ 7 validé le 5 décembre à midi).
2. TIP 1 : `tclAnnotNotes.c`, puis `tclAnnotObj.c` réduit : `tclTypeCompact.c`,
   `tclTypeCollections.c`, `tclTypeRegisterOps.c` (faits).
3. TIP 5 : `tclTypeBinary.c`, `tclTypeCompact.c` (faits). Le pas sur les bits reste dans
   `tclTypePath.c` (décidé le 5 décembre au soir) : quatre petites fonctions (≈ 70 lignes :
   `BitsPos`, `BitsSlice`, `BitsSliceType`, `BitsStride`) et deux cas dans la marche des
   chemins, liés aux statiques du langage des chemins (`ListIndex`, `RangeSpec`,
   `PathErr`, `IndexStep`) ; le travail sur les bits lui-même est déjà dans
   `tclTypeBinary.c` (`TclBitsGet`, `TclBitsGather`). Les sortir exporterait le langage
   des chemins pour 70 lignes.
4. TIP 3 : `tclTypeProc.c` (fait).
5. Optimisations : `tclTypeMap.c`, `tclTypeVectorize.c`, `tclTypeStraight.c` (faits) ;
   `tclTypeExprTree.c` (fait, en attente du patch 9).
6. TIP 2 (fait) : le reste de `tclTypes.c` par notion : `tclTypeCmd.c`, `tclTypeFamily.c`,
   `tclTypeCompile.c`, `tclTypeAlgebraic.c` (sommes et produits) ; `tclTypeCollections.c`
   et `tclTypeRegisterOps.c` (depuis `tclAnnotObj.c`). L'entrée des bibliothèques
   externes (`TclTypesRegisterOps`, `Ext*`) a rejoint `tclTypeRegisterOps.c` (fait).
7. À chaque étape : construction sans avertissement, les tests, les fuzzers, valgrind ;
   aucun changement de comportement.
8. Étape à part : les deux enveloppes (§ 7), les accesseurs (annotation, type, contenu) et
   l'API de la forêt.
   **Temps 1 fait (5 décembre, nuit)** : tous les accès à l'enveloppe passent par des
   macros — `TCL_ANNOT_V/S`, `TCL_ANNOT_IR_V/S/SET/SETV/SETS` (dans `tclTypes.h`, car
   `TCL_ANNOT_CONTENT` et `TCL_ANNOT_CONV` du noyau s'en servent), `TYPEREF_TP/VARIANT/
   IR_SET`, `ANNOTSTATE_T/N/IR_SET` (dans `tclAnnotInt.h`). Code machine identique avant
   et après pour `tclAnnotObj.c`, `tclAnnotNotes.c`, `tclTypeRegisterOps.c`,
   `tclTypeCollections.c` ; dans `tclTypeCompact.c`, un test écrit « pas de variante »
   (`TYPEREF_VARIANT(ct) != -1`) au lieu de « ptr2 non nul » (3 instructions). Il reste
   43 fonctions qui lisent l'enveloppe : 27 y cherchent le type résolu (elles iront à
   l'enveloppe de type), 16 n'y cherchent que le contenu, l'état ou les notes. Les sources
   maîtresses du découpage (`split/tout.sh`) ne correspondent plus : le découpage est
   clos, on édite désormais les fichiers découpés.

   **Temps 2a fait (6 décembre, nuit)** : les lecteurs passent par une **vue logique**
   (`TclAnnotGetView` : contenu V, T, notes N ; `TclAnnotViewTN`) et les chemins rapides
   par le **typé pur** (`TclTypedRef` : le typeref d'une valeur typée sans annotation, ou
   NULL ; `TclTypedContent`). Ne lisent plus la représentation que les procédures du type
   d'objet (libérer, dupliquer, chaîne) et six écrivains : `TclAnnotMake`,
   `TclAnnotSetContent`, `TclAnnotSwapContent`, `TclTypeNormContent`, `AnnotExpireEx`,
   `TclAnnotExpireFrom` (plus `SetStateInPlace` sur l'objet {T, N}). C'est la surface du
   temps 2b. Vérifié : 152 tests, fuzzers, valgrind ; +0,01 % à +0,20 % d'instructions.

   **Temps 2b fait (6 décembre, nuit)** : l'objet **`typed`** (Typé(V)) existe. Même
   disposition que `annotated` (ptr1 = V, ptr2 = typeref) et mêmes procédures pour
   l'instant (libérer, dupliquer, chaîne, liste abstraite). `TclAnnotMake` choisit la
   forme : un T résolu fait `Typé(V)` ; avec des notes, `Annot(Typé(V))`, état {NULL, N}
   (la vue fusionne : V, T, N). Relevé du 6 décembre (152 tests, 3 318 constructions) :
   aucune annotation sans type n'est posée par `TclAnnotMake` au-dessus d'une valeur
   typée ; les notes d'une valeur typée sont des données (`ok`, `n1=v1`, `src=capteur` :
   ~1 900) ou des options de mot en attente qui portent sur la valeur entière (textes de
   type pour `cast`, `match`, `convert` : `mm`, `list`, `temp/celsius` ; étiquettes de
   variante `/some`, `/tEXt`, `/p` : ~1 400). Une première version répétait le typeref
   dans l'état pour distinguer ces cas : inutile (l'échec de t140 venait d'une condition
   ajoutée à la fusion v17a), retirée. `TclIsAnnotated`,
   `TCL_ANNOT_P` reconnaissent les deux ; `TCL_ANNOT_CONTENT/CONV` rendent le contenu
   d'**un niveau logique** (`TclAnnotContent` : celui de la vue ; un chemin direct pour
   `Typé(V)`). L'expiration (piste B) ne touche que l'enveloppe d'annotation ; quand
   plus rien n'est écrit, `Annot(Typé(V))` redevient `Typé(V)` sur place.
   `tclCompact.h` (en-tête public) traverse les deux enveloppes.
   Vérifié : 152 tests, cinq fuzzers, valgrind sur douze tests (notes, piste B,
   variantes, éléments typés, cases, écritures sur place), tests du cœur (6 684, 0
   échec), exemples C (cproc). Coût : +0,07 % à +0,11 % ; +0,8 % sur
   `t160_voie_complexe` (conversions du noyau : deux comparaisons au lieu d'une).
   **Attention** : `tclTypes.h` change ; les fichiers du noyau qui l'incluent doivent
   être recompilés (`maj.sh` fait `make clean`).

   **Temps 2c, premier pas (6 décembre, matin)** : les deux types d'objet ont leurs
   procédures de liste. Sur `Annot(Typé(V))`, les lectures (longueur, élément, éléments,
   `in`) passent à l'enveloppe intérieure, qui a les éléments typés et ses chemins
   rapides ; les écritures (`lset`, `lreplace`…), la tranche et l'inversion gardent le
   chemin général. Constaté en route (avant comme après) : `lset` ou `lreplace` sur une
   liste typée tenue par une variable NON typée rend une liste nue (type et notes
   perdus).

   **Temps 2c, deuxième pas : la V3 de `Tcl_ObjType` (6 décembre, matin).** Patch
   `enveloppe-v3` (`tcl.h`, `tclObj.c`, `tclDictObj.c`) :
   - `tcl.h` : `Tcl_ObjTypeContentProc`, `Tcl_ObjTypeSetContentProc`, les cases
     `contentProc` et `setContentProc` à la fin de `Tcl_ObjType`, `TCL_OBJTYPE_V3`, les
     usages `TCL_CONTENT_ANY/NUMBER/INT/DOUBLE/BOOLEAN/LIST/DICT/STRING/CACHE`. Les
     macros V0, V1, V2 complètent les cases (zéros) ; `TCL_OBJTYPE_V2` met `version` à
     `offsetof(Tcl_ObjType, contentProc)` : un type V2 garde exactement la taille et le
     comportement d'avant, `TclObjTypeHasProc(o, contentProc)` y rend NULL sans lire
     la case.
   - `tclObj.c` : `TclEnvelopeUnwrap` (peut refuser), `TclEnvelopeContent` (jamais) ;
     le booléen descend par eux.
   - `tclDictObj.c` : les lectures et la copie pour écriture descendent par eux
     (`TCL_ENVELOPE_P`) ; ce qui est propre aux dict typés garde `TCL_ANNOT_P`.
   - `tclTypes.h` : `TCL_ENVELOPE_P` ; `TCL_ANNOT_UNWRAP`, `TCL_ANNOT_CONV`,
     `TCL_ANNOT_CONTENT` descendent par `contentProc` (tous les points de conversion du
     noyau, sans les toucher) ; `TCLWANT_*` = `TCL_CONTENT_*`.
   - `tclAnnotObj.c` : nos deux types sont V3 ; `AnnotContentProc` rend le contenu
     logique (`ANY`), l'objet qui portera un cache (`CACHE`, `TclCompactConv`), ou
     applique les règles strictes des types (`TclAnnotUnwrap`). `setContentProc` : NULL
     pour l'instant (les écritures de dict passent par une copie, revalidée par la
     variable typée).
   Vérifié : construction complète sans avertissement, 152 tests, fuzzers, valgrind,
   toute la suite du cœur (51 095 tests, 8 échecs, tous `httpProxy.test`, sans
   réseau, comme avant). Coût : +0,06 % à +0,08 %, +0,6 % sur `t160_voie_complexe`.

   **Temps 2c, troisième pas : l'API de la forêt (6 décembre, matin).** En-tête
   public `tclAnnot.h` ; les fonctions à la fin de `tclAnnotNotes.c` (exportées par la
   bibliothèque ; la table des stubs viendra avec la TIP). Écarts avec l'esquisse du § 7 :
   `Tcl_NewAnnotatedObj` prend un `interp` (une option de mot s'inscrit pour expirer
   avec la commande) ; `Tcl_GetAnnotatedValue` rend la valeur sans l'annotation (la
   valeur typée s'il y en a une) ; `Tcl_GetAnnotationFromObj` veut une seule racine
   (sinon « more than one annotation ») ; un texte écrit `{a,b}mot` est lu comme une
   forêt. Les écritures passent par `note`/`annotate` et prennent le résultat sur
   place (même chaîne). Commande `testannotation` (dans `tclTest.c`) et
   `tests/annotation.test` (23 tests, tcltest) : patch `testannotation`. Vérifié :
   23/23, valgrind propre, 152 tests du paquet.

   **Temps 2c, quatrième pas : le setter (6 décembre, fin de matinée).** Deux sortes
   d'écriture, deux règles :
   - *une modification est un calcul* (règle déjà en place) : `lset`, `lreplace`,
     `linsert`, `incr`, `dict set` rendent une valeur ordinaire ; une variable sous
     contrat la retype au rangement. Les procédures d'écriture de liste de l'enveloppe
     d'annotation n'ont donc rien à transmettre à l'intérieure : elles passent par le
     même chemin. `incr` passe par la descente générique (`TCL_ENVELOPE_P`).
   - *remplacer le contenu en gardant l'enveloppe* : c'est le `setContentProc`, comme le
     dit le commentaire de `tcl.h`. `Typé(V)` valide le nouveau contenu contre le type
     (une somme garde sa variante si elle convient), le met dans la forme du type
     (cases), ou refuse ; `Annot(Typé(V))` passe l'écriture à l'intérieure, les notes
     restent ; `Annot(V)` remplace le mot, l'annotation reste. Un contenu annoté est
     refusé (l'annotation est dehors).
   Noyau (`enveloppe-setcontent.patch`) : `TclEnvelopeSetContent` (`tclObj.c`) ; un
   objet qui n'est pas une enveloppe est son propre contenu (il devient une copie du
   nouveau). API : `Tcl_SetAnnotatedValue` (pendant de `Tcl_GetAnnotatedValue` ; une
   valeur typée donnée remplace la valeur typée), `testannotation setvalue`,
   7 tests de plus dans `tests/annotation.test` (30). Les écritures internes sur place
   (bits, `lset` rapide) gardent `TclAnnotSwapContent` : l'élément y est déjà vérifié,
   une revalidation de toute la liste coûterait O(n) par écriture.
   Vérifié : 152 tests, 30/30, fuzzers sans écart, valgrind propre, suites du cœur
   `incr`, `dict`, `lset`, `listObj`, `obj`, `lindex`, `lreplace`, `linsert` (4 398,
   0 échec).

   Suite : renommer côté API (`TclIsAnnotated` → « enveloppe ») ; le sens des annotations
   sur les valeurs reçues, régi par le contrat de la variable (discussion du 6 décembre :
   un seul préfixe, des règles par sorte de type, opération `accept` du descripteur de
   type, TIP 2).
9. Portage sur 9.1 + lot 759, série par série ; l'arbre canonique dans le patch 9.
