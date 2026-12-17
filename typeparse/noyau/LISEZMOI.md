# Intégration au noyau Tcl 9.0 (branche core-9-0-branch)

1. Copier les fichiers `tclTypes*.{c,h}`, `tclAnnotObj.c`, `tclTypedVar.c`,
   `tclTypePath.c`, `tclTypeGeneric.c`, `tclTypeParse.c`, `tclVarRef.c`
   (dossier parent) dans `generic/`.
2. Dans la racine des sources : `patch -p1 < noyau/integration-noyau.patch`
   (tcl.h, tclInt.h, tclBasic.c, tclParse.c, tclCompile.c, tclCompCmdsSZ.c,
   tclExecute.c, tclVar.c, tclNamesp.c, unix/Makefile.in).
3. `./configure && make && ./tclsh tests_tclsh/t4_chemins_liens.tcl`.

Suites standard (set, var, upvar, parse, compile, expr, append, incr,
namespace, proc) : 3388 réussis / 13 en échec. Les 13 échecs testent tous
l'ancienne erreur « extra characters after close-brace », devenue
l'annotation `{type}mot` : à réécrire dans la suite de tests.

## Arbre TIP 759 (tcl-9-0-expr-cmd)

Utiliser `integration-noyau-tip759.patch` (même procédure, `patch -p1`) :
l'ancien patch visait core-9-0-branch et son contexte diffère dans tcl.h
(TCL_TOKEN_CMD_IN_EXPR). Si `TCL_TOKEN_ANNOT` est « non déclaré », le hunk de
tcl.h n'a pas été appliqué : ajouter à la main, après TCL_TOKEN_EXPAND_WORD,
`#define TCL_TOKEN_ANNOT 512`.

## Listes abstraites (Tcl 9)

Le type d'objet `annotated` est un `Tcl_ObjType` V2 : `lindex`, `llength`,
`lrange`, `lsearch`, `foreach`, `in`, `lappend`, `lset`, `lreplace`... passent
par ses procédures de liste. Un scalaire typé est un seul élément ; les
modifications sont revalidées contre le type.
`listes-abstraites.patch` (tclListObj.c, `patch -p1`, valable pour les deux
arbres) fait passer `lappend` par la `replaceProc` d'un objet qui en possède
une. Tests : `tests_tclsh/t9_*.tcl`, `t10_*.tcl`.
## Conversions du noyau (TclAnnotUnwrap)

`conversions-annotees.patch` (après `integration-noyau*.patch`, `patch -p1`)
branche `TclAnnotUnwrap` dans `tclObj.c` (nombres, booléens), `tclStringObj.c`
et `tclBinary.c` (chaînes, octets), `tclExecute.c` (`TclIncrObj`) et
`tclDictObj.c` (lecture sur le contenu ; les commandes qui réécrivent une
variable travaillent sur une copie, que la variable typée revalide). Avant, la
plupart des commandes (`expr`, `string length`, `if`, `incr`, `dict get`...)
convertissaient l'objet annoté en place et la variable perdait son type.
Ordre : `integration-noyau*.patch`, `conversions-annotees.patch`,
`listes-abstraites.patch`. Test : `tests_tclsh/t11_conversions.tcl`.

La fuite de `lset` (référence en trop, via `TclLsetList`) est corrigée par
`lset-reference.patch` (v15o).

## Windows : MSYS2 / MinGW-w64

Fichiers : `windows-mingw.patch` (à appliquer **après** les autres patches) ajoute
les 7 objets (`tclTypes`, `tclTypeParse`, `tclTypeGeneric`, `tclAnnotObj`,
`tclTypedVar`, `tclTypePath`, `tclVarRef`) à `win/Makefile.in` (mingw) et
`win/makefile.vc` (nmake/MSVC). Les `.c` de `generic/` sont compilés par la
règle implicite via `VPATH`, aucune règle supplémentaire n'est nécessaire.

Dans un shell « MSYS2 MINGW64 » (paquets : `pacman -S make patch autoconf
mingw-w64-x86_64-gcc mingw-w64-x86_64-zlib`) :

    cd tcl-9-0-expr-cmd
    cp /chemin/typeparse/{tclAnnotObj.c,tclTypes.c,tclTypeParse.c,tclTypeGeneric.c,\
    tclTypedVar.c,tclTypePath.c,tclVarRef.c,tclTypes.h,tclTypesInt.h} generic/
    patch --binary -p1 < noyau/integration-noyau-tip759.patch
    patch --binary -p1 < noyau/conversions-annotees.patch
    patch --binary -p1 < noyau/listes-abstraites.patch
    patch --binary -p1 < noyau/windows-mingw.patch
    cd win && ./configure --enable-64bit && make -j4 tclsh

Notes :
- Le patch `integration-noyau*.patch` modifie aussi `unix/Makefile.in` : sans
  conséquence sous Windows. Si `patch` signale des fins de ligne, utiliser
  `--binary` ou `dos2unix` sur les `.patch` (git `core.autocrlf=false`).
- Le banc de test sans noyau : `cd test && make -f Makefile.mingw` (pas
  d'ASan/UBSan sous mingw ; l'ancien `Makefile` est réservé à Linux).
- Les formats `printf` du code utilisent `%lld` + cast : sûrs avec le `long` 32 bits de Win64.
- Les tests `tests_tclsh/*.tcl` se lancent avec `./tclsh.exe` en définissant `TCL_LIBRARY`.

## Correctif TIP 759 : appels de fonction dans ( ... )

`tip759-fonctions.patch` (indépendant des autres) corrige un plantage de
l'instantané TIP 759 : dans `tclCompExpr.c`, `CompileExprTree`, le cas
`NULL_FUNC` faisait `funcObjv++` alors qu'aucun nom n'est ajouté à `funcList`
pour une parenthèse ; `[(sqrt(4.0))]` lisait donc un nom de fonction hors
tableau (segfault, ou `invalid command name "tcl::mathfunc::"`).

## Affectation destructurante dans expr : `(a,b,c) = $L`

`tip759-lassign.patch` (à appliquer après `tip759-fonctions.patch`, sur
`generic/tclCompExpr.c`) ajoute au lexème LIST l'équivalent de `lassign` :

    expr {(a,b,c,d) = $L}          ;# a,b,c,d reçoivent les 4 premiers éléments
    expr {(h,t) = [list 1 2 3]}    ;# les éléments en trop sont ignorés
    expr {(p,q,r) = {1 2}}         ;# les éléments manquants donnent ""

* Valeur de l'expression : la liste affectée (la valeur de droite).
* Analyse : à l'ouverture d'une parenthèse, `FindTupleTarget` cherche la
  parenthèse fermante et regarde si elle est suivie d'un `=` isolé (pas `==`).
  Si oui, les mots nus à l'intérieur sont des noms de variables.
* Compilation : `ASSIGN` dont l'opérande gauche est un LIST émet, pour chaque
  nom, `OVER/LIST_INDEX_IMM/OVER/LIST_INDEX_IMM/STORE_STK/POP`, puis
  `REVERSE 2; POP` (sémantique de `lindex`, donc "" si l'élément manque).
* Les variables typées valident chaque affectation (voir t12_lassign_expr.tcl).
* Imbrication : `((a,b),c,(d,(e,f))) = $N` avec `$N` = `{{1 2} 3 {4 {5 6}}}`
  (profondeur max 32). `EmitTupleStores` parcourt l'arbre cible (COMMA,
  LIST, OPEN_PAREN) et émet, pour chaque nom, le chemin d'indices
  `LIST_INDEX_IMM i j ...` dans la liste de noms et dans la valeur.
* Dans un corps de procédure, les instructions s'enchaînent avec `;` :
  `proc f {P} {( (x,y) = $P; [expr {hypot($x,$y)}] )}`.

## L'opérateur `is` : `expr {z is Complex}`

`tip759-is.patch` (après `tip759-lassign.patch`, sur `generic/tclCompExpr.c`) +
la commande `::tcl::mathop::is` (dans `tclTypes.c`, fournie avec les sources).

    set {Complex}z re 3 im 4
    expr {z is Complex}         ;# 1
    expr {n is int}             ;# variable {int}n
    if {z is Complex && w is Complex} { ... }
    expr {$name is int}         ;# $name contient le NOM de la variable

* Gauche : le NOM d'une variable (mot nu, ou `$v`/chaîne qui contient le nom).
  Droite : un type, écrit tel quel (`int`, `list.int`, `::ns::t`, `tree(int)`)
  ou obtenu par `$T`.
* Vrai si la variable est typée et que son type déclaré est inclus dans le
  type demandé ; si elle n'est pas typée, vrai quand sa valeur est valide pour
  le type. Variable absente : faux. Type inconnu : erreur.
* Lexème `IS_TYPE` (binaire, précédence de `==`/`in`, non constant). Après
  `is`, l'analyseur lit le type comme un texte littéral ; avant `is`, un mot nu
  est accepté comme nom de variable (`IsTypeAhead`).
* Compilation : `[nom type]` + `::tcl::mathop::is`, `REVERSE 3`, `REVERSE 2`,
  `INVOKE_STK 3`, donc sans nouvelle instruction.
* Limites : pas d'élément de tableau à gauche (`a(1) is int` serait un appel de
  fonction) ; `is` seul, pas de `isnt` (écrire `!(x is T)`).
* v18c (`is-affectation.patch`, à appliquer après `membres-barre.patch`) : une
  affectation entre parenthèses désigne sa variable, comme une lvalue de C++ :
  `(r = [ouvrir $fn]) is result/ok` affecte puis teste `r` ;
  `(r is T = v) is U` déclare, affecte puis teste. `AssignUnderIs` reconnaît une
  affectation à gauche de `is` (à travers `OPEN_PAREN` et `NULL_FUNC`) ; la
  compilation garde le nom : `over 1`, `reverse 2`, `storeStk`, `pop` (dans une
  procédure, le nom n'est pas pris comme locale compilée directe : `storeStk`
  la trouve par son nom) ; pour la déclaration, `over 2`, `reverse 4`,
  `reverse 3` avant `declare`, puis `pop`.
* v18d (`is-tuple.patch`, après `is-affectation.patch`) : `((a,b) = $Z) is T` teste la valeur affectée
  (`IsLeftTupleAssign` : `is` appelle `::tcl::unsupported::isvalue valeur type`
  au lieu de `::tcl::mathop::is`) ; `(a,b) = Z is T`, sans parenthèses (le tuple
  recevrait le booléen de `is`), lève une erreur qui donne les deux écritures.

## Affectation typée dans expr

`tip759-affectation-typee.patch` (après `tip759-is.patch` ; touche
`tclCompExpr.c` et `tclExecute.c`) + `::tcl::unsupported::declare` (dans
`tclTypes.c`).

    expr {z is Complex = (3,4)}   ;# déclare z : Complex ET lui affecte (3,4)
    expr {z = (5,6)}              ;# z déjà typée : valeur validée par son type
    expr {z(re) = 10}             ;# affectation d'un champ (ou d'un élément de tableau)
    expr {n is int = 42}

* `x is T = v` : l'affectation dont la gauche est un `is` n'évalue pas le test ;
  elle appelle `declare nom T v`, équivalent de `set {T}nom v`. Une variable
  déjà d'un autre type refuse (typage strict).
* `z(re) = v` : un mot nu suivi de `(...)` puis d'un `=` isolé (ou de `is`) est
  un nom de variable, pas un appel de fonction. À l'exécution, `INST_STORE_STK`
  sépare `z(re)` et passe par `TclTypedVarSetElement` (le champ est revalidé).
* Pas de tuple nommé `(re:3, im:4)` : `:` est déjà le `?:` de expr.

## `nom is cmd` : une commande appelée comme fonction de expr

Pas de patch noyau : seul `tclTypes.c` change (`IsCmdOp`, dans
`::tcl::mathop::is`).

    proc new {re im} { list [expr {double($re)}] [expr {double($im)}] }
    expr {new is cmd}                  ;# 1, et new devient une fonction de expr
    expr {new(3,4)}                    ;# 3.0 4.0
    expr {z is Complex = new(5,6)}
    expr {(new is cmd; (a,b) = new(7,8); $a+$b)}

* Vrai si NOM est une commande (cherchée depuis l'espace de noms courant puis
  le global), faux sinon.
* Si elle existe, un alias `::tcl::mathfunc::<queue du nom>` la désigne : c'est
  le mécanisme normal des fonctions de expr, donc `new(3,4)` appelle
  `new 3 4`. Un alias déjà présent n'est pas écrasé. L'alias est global (pas
  limité à l'espace de noms) et suit la commande par son nom complet.

## type-get.patch : `type get`

Ajoute la sous-commande `type get valeur` (generic/tclTypes.c seul) : elle
rend le nom du type d'une valeur, donc d'une variable typée avec `type get $x`.

    set {int}n 5            ; type get $n   ;# int
    set {list.int}L 1 2 3   ; type get $L   ;# list<int>
    set M {list}{}          ; type get $M   ;# list
    expr {z is Complex = (3,4)} ; type get $z ;# Complex

Une valeur sans annotation rend la chaîne vide. Pour tester le type d'une
variable par son nom, l'opérateur `is` de expr reste l'outil. À appliquer
après tous les autres patches (-p1, depuis la racine de l'arbre).

## elements-types.patch : éléments de liste typés, `{i}5`, `Val/i`

À appliquer après type-get.patch et avertissements.patch (-p1, racine de
l'arbre ; 4 fichiers : tclTypes.c, tclAnnotObj.c, tclTypedVar.c, tclTypePath.c).

- `foreach`, `lmap`, `lindex`, `lrange`... sur une liste `list.T` rendent des
  éléments enveloppés dans le type T : `type get $e` -> int, Complex, Val/i.
  L'enveloppe est posée une fois, dans le contenu de la liste, à la
  première lecture (chaîne inchangée). Les listes de strings (`{list}`,
  `list.string`) ne sont PAS enveloppées : une valeur string est un seul
  élément pour les commandes de liste, ce qui casserait `lindex $L 2 1`
  sur {a b {c d}}. Leur type se lit par `$L(i)`.
- Liste de sommes : `set {list.Val}L {i}5 {s}hello` est accepté ; la balise
  est conservée (type get -> Val/i / Val/s), y compris par `$L(i)`.
  Sans balise, la variante est déduite par revalidation.
- `Val/i` s'écrit aussi `{Val/i}5`, comme `{Val}{i}5` ; `set {Val/s}w 7`
  choisit la variante s. `type get` rend `Val/i` pour une somme.
- Conséquence : une variable qui reçoit une valeur typée prend ce type
  (comme avec `set`). Réutiliser le même nom de variable de boucle pour
  des éléments de types différents -> "type mismatch" ; `unset e` entre
  les boucles.

## lindex-abstrait.patch : lindex à plusieurs indices

Correctif du noyau (generic/tclListObj.c, TclLindexFlat). `lindex $Q 2 1`
convertissait en liste ordinaire la valeur de la variable Q (SetListFromAny
sur l'objet lui-même) : l'annotation était détruite en silence (`type get
$Q` rendait ensuite "" et `$Q(0)` échouait). Pour un objet dont le type
fournit une procédure d'index (listes abstraites : valeurs annotées, suites
de lseq), on passe maintenant par cette procédure. Indépendant des autres
patches (le fichier est celui de Tcl 9.0.5). Tests noyau lindex, lset,
listObj, lseq, list, lrange, foreach : aucun échec.

## liste-string.patch : `list.string` à éléments atomiques

À appliquer après elements-types.patch (6 fichiers : tclTypes.c, tclTypes.h,
tclTypesInt.h, tclTypeParse.c, tclTypedVar.c, tclAnnotObj.c).

`list.string` écrit explicitement est désormais un type distinct de la liste
nue `{list}` : son nom est `list<string>` (TclTypesMakeListExplicit). Ses
éléments sont enveloppés à la lecture comme ceux de `list.int` : ils sont
atomiques, un élément n'est pas redécoupé en mots.

    set {list.string}L {hello world} {coucou à vous}
    foreach e $L {foreach f $e {puts $f}}   ;# 2 écritures
    lindex $L 1 1                           ;# vide (hors limites)

La liste nue `{list}` garde le comportement de Tcl (5 mots ci-dessus ;
`lindex $L 2 1` sur {a b {c d}} donne d). Les deux types s'incluent
mutuellement (`L is list`, `A is list.string`) et s'affectent l'un à
l'autre (TclTypeSame). Pour redécouper un élément : `split` ou `lindex`
sur la chaîne d'une liste nue.

## avertissements-shadow.patch

tclTypeGeneric.c : variable `q` renommée `qp` (-Wshadow).

## atomique-profond.patch et foreach-abstrait.patch : atomicité à tous les niveaux

À appliquer après liste-string.patch. atomique-profond.patch : tclAnnotObj.c ;
foreach-abstrait.patch : tclCmdAH.c (noyau, indépendant).

Un scalaire annoté (élément atomique d'une `list.T`, `{string}s`, `{int}n`)
est une liste d'UN élément qui est LUI-MÊME, annotation comprise : `foreach f
$e`, `lindex $e 0`, `lmap` rendent e. Le type se conserve (`type get $f` ->
string) et l'atomicité aussi, à n'importe quelle profondeur d'imbrication.
Avant, l'élément rendu était le contenu nu : le type était perdu au 2e niveau
et le texte redécoupé en mots au 3e.

    set {list.string}L {hello world} {how are you ?}
    foreach e $L {foreach f $e {foreach g $f {puts [type get $g]:$g}}}
    ;# string:hello world / string:how are you ?

getElementsProc doit rendre un tableau qui vive autant que l'objet : une
case par objet dans une table propre au thread (SelfCell), libérée avec
l'objet (FreeAnnotated).

foreach-abstrait.patch corrige un défaut du noyau 9.0 révélé par ce
changement (reproductible dès qu'une liste abstraite rend un élément qui
dépend de sa copie) : EachloopCmd crée aCopyList = Tcl_DuplicateObj(liste
abstraite) SANS référence, alors que ForeachCleanup fait un DecrRefCount. Si
la variable de boucle a retenu la copie, elle est libérée sous elle
(lecture après libération, plantage tardif dans l'allocateur). Correctif :
un Tcl_IncrRefCount. Vérifié avec valgrind sur un noyau compilé -DPURIFY
(aucune erreur) et les tests noyau foreach, lmap, lindex, lset, list,
listObj, lseq.

## variables-boucle.patch  (à appliquer après foreach-abstrait.patch)

Les variables de boucle perdent leur type juste avant chaque affectation
(`foreach`, `lmap`, `dict for`, `dict map`, et le filtre de `dict filter`),
au niveau global comme dans une procédure :

* `tclTypedVar.c` : `TclTypedVarForget` (remplace la valeur annotée par son
  contenu brut et retire `VAR_TYPED`) et `TclTypedVarForgetByName`.
* `tclCmdAH.c`, `tclDictObj.c` : appel avant chaque `Tcl_ObjSetVar2` des
  variables de boucle (chemin commande, utilisé hors procédure).
* `tclExecute.c` : `INST_FOREACH_STEP` oublie le type, et une valeur annotée
  passe désormais par `TclPtrSetVarIdx` (même comportement que le chemin
  commande : la variable adopte le type de l'élément reçu).
* Nouvel opcode `INST_TYPE_FORGET` (tclCompile.h/.c, tclExecute.c) émis par
  `dict for` / `dict map` compilés (tclCompCmds.c).

Après la boucle, la variable garde le type du dernier élément reçu (comme
après un `set`). `for` n'a pas de variable de boucle propre : ses variables
sont affectées par vos scripts d'initialisation et de pas, donc non
concernées. Test : `tests_tclsh/t19_variables_de_boucle.tcl`.

## list-any.patch  (à appliquer après variables-boucle.patch)

Nouveau type prédéfini `any` et listes hétérogènes `list.any` : chaque
élément conserve sa propre annotation (int, double, string, list, somme…),
est atomique, et ses éléments plats sont typés `any`.

    set {list.any}L {int}1 {double}1.0 {string}{a b} {list}{e f g} plain
    foreach e $L {puts "[type get $e]:$e"}    ;# int:1 double:1.0 string:a b …

* `$L(i)`, `lindex`, `foreach`, `lmap` rendent l'annotation de l'élément ;
  `lappend L {int}7` la conserve ; `{int}abc` est refusé à la construction.
* Un argument annoté qui est lui-même une liste n'est pas déplié : c'est
  un seul élément (`set {list.any}Q $N` donne une liste d'un élément).
* `{list}` nu reste la liste classique de Tcl (éléments sans type).
* Fichiers : tclTypes.c/.h (`TclTypeIsAny`, builtin `any`), tclTypedVar.c
  (BuildList, TclTypedConform, lappend), tclTypePath.c (WrapSlot).
* Test : `tests_tclsh/t20_list_any.tcl`.

## valeurs-en-procedure.patch  (à appliquer après list-any.patch)

Une valeur typée gardait son type au niveau global mais le perdait dans une
procédure compilée : `proc f {t} {puts $t(x)}` appelée avec un objet typé
échouait (« variable isn't array »), de même `set r $q` dans une procédure.
Cause : les chemins rapides du compilateur (liaison des arguments dans
`InitArgsAndLocals`, `INST_STORE_SCALAR`) n'activaient pas VAR_TYPED.

* `tclProc.c` : un argument annoté (ou le dernier argument) est marqué typé
  à la liaison (`TclTypedVarAfterStore`).
* `tclExecute.c` : `INST_STORE_SCALAR` passe par le chemin lent quand la
  valeur est annotée.

Conséquence voulue (comme `set` au niveau global) : un argument typé est
strict dans la procédure ; `set t abc` sur un `int` échoue. Les arguments
ordinaires ne changent pas. Test : `tests_tclsh/t21_valeurs_typees_en_procedure.tcl`.
Exemple : `exemples/reseau_couches.tcl`.

## somme-balisee.patch  (à appliquer après valeurs-en-procedure.patch)

Une somme dont deux variantes ont la même forme (par ex. `{texte}tEXt` et
`{autre}inconnu`, toutes deux « deux chaînes ») ne pouvait pas vivre dans
une liste : la balise explicite `{tEXt}$t` était oubliée à la validation de
l'élément (« ambiguous variant … give the variant name »), et `lappend`
la supprimait.

* `tclTypes.c` (ValidateG) : un élément déjà balisé garde sa variante.
* `tclTypedVar.c` : `TclTypedConform` transmet la variante choisie, et
  `lappend` à une liste de sommes conserve l'annotation de l'élément.

Test : `tests_tclsh/t22_somme_balisee.tcl`. Exemple : `exemples/png_somme.tcl`
(PNG décrit par un type somme : IHDR, tEXt, IDAT, IEND, inconnu).

## produit-ambigu.patch  (à appliquer après somme-balisee.patch)

> **v13 : remplacé** par `types-produit-etiquettes.patch` (forme nom/valeur nue supprimée).

Un type produit appelé avec n arguments pour n champs (n pair) peut se lire
en positionnel (une valeur par champ) ou en nom/valeur (n/2 couples, champs
omis par défaut). `set {png}p chunks $blocs` donnait silencieusement
signature = "chunks". Désormais, `BuildProduct` essaie les deux lectures
sans effet de bord (`ProductTryPositional`, `ProductTryNameValue`) :

* une seule valide : on la prend (`set {trace}t texte a` est lu nom/valeur,
  `niveau` prenant son défaut, au lieu d'échouer en positionnel) ;
* les deux valides : erreur « ambiguous arguments for T … name every field » ;
* aucune : lecture positionnelle, avec son message d'erreur habituel.

La règle positionnelle est conservée. Test : `tests_tclsh/t23_ambiguite_produit.tcl`.

## produit-champ.patch  (à appliquer après produit-ambigu.patch)

Même écriture pour les champs d'un produit que pour les variantes d'une somme :
`set {paire}p {paire/nom}Jean` fixe le seul champ `nom` ; les autres champs
prennent leur défaut (`Jean 0`). Le préfixe `{T/champ}` n'est reconnu que si
`T` est le type construit et seulement pour UN argument ; champ inexistant :
« unknown field "zz" in paire » ; un autre type (`{aut.nom}x`) : message
dédié depuis v15l. Le préfixe n'a jamais de sens de champ en dehors d'un
produit. Test : `tests_tclsh/t24_produit_champ.tcl` (+ `.out`).

## produit-optionnel.patch  (à appliquer après produit-champ.patch)

Dans une définition de produit, `?=` est un synonyme de `=` pour la valeur par
défaut d'un champ : `{int}age ?= 3`, comme `dict(x, z?=0)`. L'ancien `=`
reste accepté. Changement local à l'analyseur lexical (`ParseTypeLexeme`
dans tclTypeParse.c). Test : `tests_tclsh/t25_champ_optionnel.tcl`.

Le chapitre « Dict et produit » du manuel est dans `MANUEL.md`.

## bitarray.patch  (à appliquer après produit-optionnel.patch)

Touche `tclTypes.c/.h`, `tclTypesInt.h`, `tclTypeGeneric.c`, `tclTypePath.c`
et `tclCompExpr.c`.

Type paramétré prédéfini `bitarray(n, ordre)` : un ENTIER de n bits (0 ≤ v <
2^n, bignum si n > 64), dont on lit et écrit les bits. L'ordre est `lsb0` (par
défaut : l'indice 0 est le bit de droite, comme `1 << i`) ou `msb0` (l'indice
0 est le bit de gauche, comme les schémas des RFC). Ce sont deux types
distincts : on ne peut pas affecter l'un à l'autre sans cast explicite.

    set {bitarray(8)}b 0xB2          ;# type get $b -> bitarray(8,lsb0)
    set {bitarray(8,msb0)}c 0xB2
    $b(1)  $b(end)                    ;# un bit : 0 ou 1 (int)
    $b(1:4)                           ;# tranche : bitarray(4,lsb0), UN entier
    set b(0) 1 ;  set b(4:7) 0        ;# écriture d'un bit / d'une tranche
    expr {"b(1:2)" = 3}               ;# dans expr : entre guillemets
    expr {popcount($b)}  expr {bitlen($b)}

* La tranche `i:j` désigne les bits i..j DANS LE SENS DE L'INDEX (msb0 : de
  gauche à droite). Le résultat est un bitarray de j-i+1 bits de même ordre.
* Hors de la largeur, la valeur est refusée : `value "256" does not fit in
  bitarray(8,lsb0) (8 bits)`. Largeur ≥ 1 ; ordre lsb0|msb0, sinon erreur.
* Implémentation : `TclType` reçoit `bitWidth`/`bitMsb0` (kind reste INT, donc
  `expr`, les conversions et `type` ordinaire marchent) ; le générique est
  défini à l'initialisation (corps `int # n ord`, drapeau `bits`) et
  `TclTypesInstantiate` pose les deux attributs. Lecture : `Step`/`StepRange`
  de tclTypePath.c ; écriture : `SetIn` (une tranche n'est admise qu'en
  dernier pas, sur un bitarray). Fonctions `::tcl::mathfunc::popcount` et
  `bitlen`.
* Correction jointe dans tclCompExpr.c : `nodes[nodePtr->left]` lisait hors
  tableau quand la gauche de `=` est une feuille (OT_LITERAL < 0), p. ex.
  `expr {"c(0:1)" = 3}` (trouvé par valgrind).

Test : `tests_tclsh/t26_bitarray.tcl` (+ `.out`).

## avertissements-hashkey.patch  (à appliquer après bitarray.patch)

tclTypeGeneric.c : `Tcl_GetHashKey` renvoie `void *` ; conversion explicite en
`const char *` (avertissement -Wc++-compat dans `Rollback`).

## type-deref.patch  (à appliquer après avertissements-hashkey.patch)

Touche `tclTypes.c/.h` et `tclTypePath.c`. Nouvelle sous-commande
`type deref VALEUR` : renvoie la valeur où chaque lien `var` est remplacé par
la valeur ACTUELLE de la variable visée (un instantané).

    set {list.var.int}refs A B C        ;# refs = ::A ::B ::C
    set v [type deref $refs]            ;# 1 2 3, de type list.int

* Le type du résultat est calculé (`TclTypeDerefType`) : `var.T` devient `T`
  (`var` seul : `string`), au travers des listes (arité conservée), des dicts
  (clés conservées) et des produits (le résultat est alors un produit
  anonyme). Une valeur sans lien est rendue telle quelle.
* Lien cassé (variable absente, appel de procédure terminé) : erreur
  franche qui nomme la case, `type deref: at 2: can't read "::C": no such
  variable`. Tout ou rien : la valeur d'origine n'est jamais modifiée.
* On ne suit pas les liens que contient la valeur d'une variable visée : un
  second `type deref` descend d'un niveau de plus.
* Non pris en charge (erreur claire) : un lien à l'intérieur d'une somme, et
  un type récursif contenant des liens (`tree(var)`).

Test : `tests_tclsh/t28_type_deref.tcl` (+ `.out`).

## deref-complet.patch  (à appliquer après type-deref.patch)

Touche `tclTypes.c`, `tclTypesInt.h` et `tclTypePath.c`. `type deref` suit
maintenant les liens à l'intérieur des SOMMES et des types RÉCURSIFS.

* `TypeData` reçoit la table `derefs` (TclType* -> type sans liens). Pour un
  produit ou une somme, le nouveau descripteur `deref(<nom>)` est enregistré
  AVANT son contenu : un type récursif (`tree(var)`, `bt`) retombe sur ce même
  descripteur au lieu de boucler. Le résultat est réutilisé d'un appel à
  l'autre (pas de croissance de la table de types).
* Somme : la variante en cours est retrouvée dans le nouveau type par son nom
  (ou par son type/sa valeur littérale si elle n'a pas de nom), car le tri
  des variantes peut avoir changé leur ordre. Un élément de liste ou de dict
  de type somme garde son annotation (sa variante).
* Seule une collection récursive sans produit ni somme (`type def L list.L`
  avec des liens) reste refusée.
* Les graphes n'ont pas de cas particulier : un lien `var.node` donne
  `node` sans descendre, donc un cycle ne boucle pas ; chaque `type deref`
  descend d'un niveau.
* Le type d'un produit rendu par `type deref` s'appelle désormais
  `deref(<nom>)` au lieu d'un nom anonyme `prod<...>`.

Tests : `t29_deref_arbres_sommes.tcl` ; `t28` ne change que pour ce nom.

## types-binaires.patch  (à appliquer après deref-complet.patch)

Touche `tclTypes.c`, `tclTypes.h`, `tclTypesInt.h`, `tclTypeGeneric.c`, `tclTypedVar.c`
et `tclTypeParse.c`. Version COMPLÈTE (dernière notation). Si tu avais déjà appliqué la
version précédente (celle avec `be.uint(16)`), applique plutôt `types-binaires-v3.patch`
(incrémental). Si tu avais la toute première (`uint(16,be)`), pars de `deref-complet`
et applique le patch complet.

Aucune syntaxe nouvelle pour les champs : un type PORTE sa représentation binaire,
comme `bitarray(n)` porte déjà sa largeur. Le `.` ne sert qu'à COMPOSER (`list(3).T`) ;
la représentation est dans les parenthèses du type lui-même.

* `int(u|s, n ?, be|le?)` : entier non signé / signé de n bits (multiple de 8, de 8 à 1024).
  `double(32|64 ?, be|le?)` : flottant IEEE. `string(ENC, N)` : texte sur N octets complété
  par des NUL ; `string(ENC, z)` : texte terminé par un NUL (2 octets en utf-16/ucs-2) ;
  `string(raw, N)` : N octets bruts. ENC : `raw ascii latin1 utf-8 utf-16le utf-16be
  ucs-2le ucs-2be`. `bitarray(n, ordre, be|le)` (le boutisme est le troisième argument,
  omis par défaut). Sans boutisme, c'est celui de l'appel (`-endian`).
* Ces formes sont construites par `TclTypesBinaryType` (tclTypeGeneric.c), appelée par le
  parseur quand `int`, `double` ou `string` reçoit des arguments ; `int` seul reste le type
  de base sans contrainte. `bitarray` reste un type générique (3e paramètre `e = auto`,
  absent du nom d'affichage).
* `TclType` reçoit `binKind`, `binSize`, `binEnd`, `binEnc` (nom d'encodage Tcl) et `refine` ;
  `CopyInto` copie les quatre premiers (pas `refine`), donc un `type def` sur un
  raffinement reste NOMINAL. Plus de noms réservés `be`/`le`, plus de qualificatifs
  `be.T` : le patch précédent est retiré.
* Validation (`ValidateG`) : plage exacte pour `int(u|s,n)` (bignum), encodage STRICT
  (`Tcl_UtfToExternalDStringEx` avec `TCL_ENCODING_PROFILE_STRICT`) et taille en octets
  pour `string(ENC,N)`, caractères <= 255 pour `string(raw,N)`, pas de NUL dans un texte.
* `TclTypeAssignable(attendu, reçu)` : ÉLARGISSEMENT automatique par inclusion des
  ensembles de valeurs. Les raffinements (`int(u|s,n)`, `double(n)`, `bitarray(n)`) entrent
  dans `int`, `double` ou un raffinement plus large (`int(u,8)` -> `int(s,16)`, `double(32)`
  -> `double(64)`, tout entier -> `double`) ; `int(u,16,be)` et `int(u,16,le)` sont
  interchangeables (mêmes valeurs). Le rétrécissement (`int` -> `int(u,8)`) reste refusé,
  ainsi que bitarray msb0 <-> lsb0. Un type défini par `type def` est nominal ; `type alias`
  donne un nom structurel (`type alias u16be int(u,16,be)`).
* Listes : le dépliage d'une liste typée dans une autre ne cache plus de rétrécissement :
  `list<int>` n'entre pas dans `list.int(u,8)` (`tclTypedVar.c`, `BuildList`). Une liste de
  `string` (non typée) est toujours validée valeur par valeur.
* `type binary TYPE` rend la représentation : `uint 2 be`, `sint 4 auto`, `float 8 le`,
  `bits 2 be`, `bytes N`, `str N ENC`, `cstring ENC`, `lit N` (somme de littéraux de même
  longueur = CONSTANTE, `type def mz {"MZ"}`), `array N R`, `product NOM {{champ R aunDéfaut} ...}`.
* Le message de sous-commande inconnue devient `... deref, get or binary`.

Tests : `t33_types_binaires.tcl` (types, élargissement, `type binary`),
`t34_alignement_chaines.tcl` (alignement, encodages, listes), `t32_layout_plat.tcl`.
Vérifié : suites du noyau sans nouvel échec, valgrind propre (build PURIFY), `-Wshadow`
`-Wc++-compat` sans avertissement.

## types-binaires-v3.patch  (incrémental)

Passe de la version précédente de `types-binaires.patch` (qualificatifs `be.T`/`le.T`,
`uint(n)`, `sint(n)`, `float(n)`, `bytes(n)`, `str(n)`, `cstring`) à la notation ci-dessus.
À n'utiliser que si cette version est déjà appliquée.

## types-binaires-niveau2.patch  (incrémental, niveau 2)

À appliquer APRÈS `types-binaires.patch` (ou `types-binaires-v3.patch`) tel que livré
avant le niveau 2. Les trois fichiers `types-binaires*.patch` aboutissent aux mêmes
sources : `types-binaires.patch` (complet, depuis `deref-complet`), `-v3` (depuis la
version avec `be.uint(16)`), `-niveau2` (depuis la version précédente, notation
`int(u,16,be)` sans niveau 2).

Tailles, nombres et positions lus dans le fichier. Une seule notation : `$champ` dans les
arguments du type (comme les paramètres `$n` des types paramétrés), ou un type entier
non signé qui sert de PRÉFIXE.

* `string(ENC, N | z | PRÉFIXE | $expr)`, `list(PRÉFIXE | $expr).T` : taille (octets) ou
  nombre d'éléments. `PRÉFIXE` : `int(u,16,be)` ou un alias (`u16be`), lu juste avant.
  `$expr` : une expression Tcl sur des champs déjà lus (`$len`, `$len - 4`, `$h(m)`).
* `at(EXPR).T` : la valeur est à la position EXPR (depuis le début de la valeur lue) ;
  le curseur séquentiel ne bouge pas.
* `S($champ)` : la somme S dont la variante est choisie par la valeur du champ (les noms
  de variantes sont les étiquettes : `type def S {{pp}1, {string(utf-8,z)}2}`).
* `TclBinDyn` (préfixe ou expression), `binAt`, `binTag`, `binBase` dans `TclType`. Ces
  types sont des COPIES de leur base avec une décoration partagée (arène `TypeData.blobs`,
  libérée à la fin) ; `TclTypeAssignable` compare les bases : `at(8).int(u,8)`, `S($tag)`,
  `list($n).T` ont les mêmes valeurs que `int(u,8)`, `S`, `list.T`.
* `$champ` dans un corps de type paramétré désigne d'abord un PARAMÈTRE du type (comme
  avant) ; sinon c'est un champ du fichier.
* `type binary` vérifie que chaque `$champ` cité est un champ DÉJÀ LU du produit courant
  ou d'un produit englobant, et décrit : `str {prefix R} ENC`, `str {expr TEXTE} ENC`,
  `array COUNT R`, `at EXPR R`, `tagged CHAMP {{variante R} ...} TYPE`.
* `at` n'est pas un nom de type réservé : seul `at(...)` suivi de `.T` est reconnu.

* **Somme à variante choisie** (patch séparé `types-binaires-somme-choisie.patch`, à appliquer
  APRÈS `types-binaires-niveau2.patch` ; `types-binaires-niveau2.patch` complet l'inclut déjà) : `S(nom)`, ou `S($p)` avec `p` paramètre de
  valeur lié, donne un type d'une seule variante. `binTag` vaut alors `=nom` : pas de champ
  sélecteur, taille connue, et `ValidateG` n'a rien à deviner (variantes de même forme).
  `type binary` lit `tagged =nom`.

Tests : `t35_niveau2.tcl`, `t36_somme_choisie.tcl`. Vérifié : valgrind propre (build PURIFY),
`-Wshadow` `-Wc++-compat` sans avertissement.


## types-binaires-somme-choisie.patch  (incrémental, après niveau 2)

Si `types-binaires-niveau2.patch` (version sans variante choisie) est déjà appliqué, appliquer
seulement celui-ci. Il touche `tclTypes.c`, `tclTypeParse.c`, `tclTypesInt.h` (et `tclTypes.h`
inchangé). Si l'arbre part d'avant le niveau 2, utiliser `types-binaires-niveau2.patch`, qui
contient les deux. Côté Tcl, remplacer `layout/filebinary.tcl` (sélecteur `=nom`, taille connue).

## Type lien `*(origine,repr,options).T` (patch types-binaires-lien)

* `tclTypes.h` : `TclBinLink` (origine, nombre de `../`, repr, null) dans `TclType.binLink`.
* `tclTypesInt.h` / `tclTypes.c` : constructeur `TclTypesMakeLink`, type `tLink`, `LinkRepr`
  (dispatch dans `BinRepr`), `lit 0` pour le littéral vide (`unit`), chemin rapide de
  `TclTypeParse` pour les noms canoniques commençant par `*(`.
* `tclTypeParse.c` : lexème `*(`, `ParseLinkArgs`, sélecteur `S(nom)` / paramètre lié.
* `tclTypeGeneric.c` : `type alias` avec paramètres (instance structurelle = le corps).
* Tests : t36 à t39. Limites : voir `CONCEPTION-lien.md` section 7bis.

### `-linkdepth` et liens de frontière

* `tclTypes.h` : `TclBinLink.ref` (type entier nominal `&`+nom du lien) et `TclType.refOf`.
  Créé par `TclTypesMakeLink`. `ValidateG`, `TclTypeAssignable`, `TclTypedConform` (tclTypedVar.c)
  et `WrapSlot` (tclTypePath.c) acceptent cette adresse à la place de la cible et gardent son annotation.
* `LinkRepr` rend `link ORIGINE REPR NUL CIBLE OPT REF NOMCIBLE` et, pour un lien déjà en cours de
  développement (type récursif), `{linkref NOM}` (pile `TypeData.linkStack`).
* `layout/filebinary.tcl` 0.6 : option `-linkdepth`, `type binary deref`, `unref`.


## Annotations locales (patch types-binaires-annotations-locales)

* `tclAnnotObj.c` : `TclAnnotResolve` traite comme valeur ordinaire (`TCLA_PLAIN`) une
  annotation brute que l'analyse des types rejette pour un caractère invalide (`BADCHAR`),
  p. ex. `{-v}$mot`, `{what?}$mot`. Le résultat de l'interpréteur est sauvé autour de l'analyse
  (il peut être la valeur à ranger). Nom inconnu, parenthèse non fermée : erreurs inchangées.
* `tclTypedVar.c` : `TclTypedVarPrepareWrite` range le contenu seul pour `TCLA_PLAIN` (variable
  non typée) et ne conserve pas l'annotation dans `append`/`lappend` sur variable typée.
* Test : `t45_annotations_locales.tcl`. Conception : `CONCEPTION-annotations.md`.

## type binary annoté (patch types-binaires-type-binary-annote)

* `tclTypes.c` : `TypeBinaryCmd` lit l'annotation brute de son argument de type
  (`TclAnnotInfo`) : `{what?}` décrit, `{sizeof?}` appelle `::fb::sizeof`, `{is?}` appelle
  `::fb::isvalid`. Une annotation inconnue terminée par `?` est une erreur ; les autres sont
  ignorées. Les verbes `decode`, `encode`, `deref`, `space` passent à `::fb::filebinary` (couche
  Tcl, qui doit être chargée) ; un type nommé comme un verbe reste décrit tant qu'aucun autre
  argument ne suit.
* `layout/filebinary.tcl` : `::fb::isvalid` (décodage à blanc, `-exact`).
* Test : `t46_type_binary_annote.tcl`. `file binary` reste en alias.

## Nom type binary / chan binary (patch types-binaires-nom-type-binary)

* Commentaires seulement côté C : la commande s'appelle `type binary` (les sources ne sont plus
  seulement des fichiers : chaînes d'octets, canaux, espaces mémoire).
* `layout/filebinary.tcl` 0.8 : ensembles `::fb::filebinary` (read write decode encode sizeof
  deref space) et `::fb::chanbinary` (read write), fusionnés dans les maps de `file` et `chan` :
  `chan binary read/write` sur un canal ; `file binary ...` reste en alias.

## set refuse une annotation locale écrite (patch types-binaires-set-annotation-locale)

* `set x {-v}$mot` (ou `{what?}`, ou `set {int}n {-v}5`) est refusé à la compilation de `set` :
  `TclCompileSetCmd` émet un appel à `::tcl::annotlocal`, qui lève
  `local annotation {-v} cannot be stored by "set": it only applies between a caller and the
  command it calls` (errorCode `TCL TYPE LOCALANNOT`). Le test se fait sur le texte du mot
  (`TclAnnotLocalWordText` : le texte est refusé par la grammaire des types avec BADCHAR).
* Une annotation locale reçue par un argument (`set b $a`) n'est pas écrite par `set` : elle
  reste tolérée et ignorée par la variable (t45). Les annotations de nom (`{mm}$x`) restent
  des casts ; un type valide fonctionne comme avant.
* Limite : la vérification se fait dans le code compilé (corps de proc, scripts, `eval`),
  pas dans un `Tcl_EvalEx` C direct.
* Test : `t47_set_annotation_locale.tcl` ; `t45` adapté (la valeur arrive par un argument).

## Notes : l'objet à deux listes (patch types-binaires-notes)

* `tclAnnotObj.c` : état `{T, N}` (objet « annotstate », immuable, partagé) derrière `ptr2` ;
  `TclAnnotNotes`, `TclAnnotNormalize`, `TclAnnotIsNoteOnly`, `TclAnnotDisplay` ;
  `TclAnnotateValue` pose une note quand le nom ne se résout pas, garde les notes lors d'un
  cast ; `TclAnnotInfo` lit la note la plus récente quand il n'y a pas de type résolu.
* `tclTypedVar.c` : une variable non typée adopte une note seule.
* `tclTypes.c` : `type get` ne rend que le type résolu ; commande `note get|has|delete`
  pour les notes.
* Test : `t48_notes.tcl` ; `t45` (`nom_inconnu`) et `t47` (`nominal`) changent : un nom
  inconnu rangé dans une variable non typée est désormais gardé comme note, plus une erreur.
* Pas d'empilage `{a}{b}$x` ; `{#}` reste à part. Détail et limites : CONCEPTION-annotations.md §6.7.

## type get ne rend que le type résolu (patch types-binaires-notes-typeget)

* Petit patch après `types-binaires-notes` : `TclAnnotDisplay(interp, v, withNotes)` ; `type get`
  l'appelle avec `withNotes = 0` (`list<int>`, vide pour une note seule). Les notes se lisent
  avec `note get`. Test `t48_notes` mis à jour (procédure `show` = type@notes).

## Le cast se fait dans les constructeurs (patch types-binaires-cast-constructeur)

À appliquer après `types-binaires-notes-typeget`. Touche `tclAnnotObj.c`, `tclTypedVar.c`,
`tclTypes.c`, `tclTypes.h` et, côté noyau, `tclProc.c` (liaison des arguments). Règles et
tableau complet des cas : doc « Constructeurs de variables : annotations, types et casts »,
résumé dans CONCEPTION-annotations.md §7.

* **Hors constructeur**, `{A}$x` ne valide ni ne caste plus rien : `A` est empilé
  (`AnnotateCore` → `TclAnnotPush`). `list {px}$x` avec `x = abc` ne lève plus d'erreur.
* **Constructeurs** (`set`, liaison des arguments de `proc`, `lassign`, `foreach`, `x = v` et
  `x is T = v` dans `expr`) : `TclAnnotSettle` dépile depuis la plus récente tant que
  l'annotation se résout, s'arrête à la première qui ne se résout pas, vérifie la cohérence
  (`contradictory annotations px and qq`), caste vers la plus récente. Une note posée avant son
  `type def` est donc résolue par le constructeur suivant.
* **Contrat** (`TclTypeEnters`) : un type entre s'il est assignable (élargissement d'un
  raffinement), ou si un type de sa chaîne de bases l'est : un nominal s'efface devant sa base
  (`dist` → `mm` → `double`, `px` → `int`). Deux nominaux sans lien de chaîne ne sont jamais
  équivalents, même de même générique (`mm` et `kg`, `couple` et `energie`). La chaîne s'arrête
  aux raffinements (`int(u,8)`, `bitarray(8)`), qui restent stricts. Une annotation non résolue
  n'empêche plus l'écriture dans une variable typée : `set {int}Position {px}100`, `px` inconnu,
  donne `int@px`.
* **Casts** (`TclTypeCast`) : `type convert` spécifique, chaîne des bases (tous niveaux),
  variante, conversion déclarée entre les génériques, puis conversions intégrées entre
  scalaires si l'un des deux côtés est structurel (`mm` → `int`, `double` → `mm`). Entre deux
  nominaux sans lien, seule une conversion déclarée vaut : sinon `unknown way to cast the value
  from mm to kg` (plus de troncature implicite `mm` → `px`).
* **Paramètres fantômes** (`tclTypeGeneric.c`) : un paramètre de `type def` absent du corps est
  permis ; il distingue les instances, qui sont des nominaux différents. Exemple d'unités :
  `type def {grandeur({string}dim, {double}f = 1.0, {double}o = 0.0)} double`, puis
  `type def mm {grandeur(L, 0.001)}` ; `mm` → `m` demande une conversion. Un `type alias`
  paramétré garde l'erreur `parameter "u" is never used` (son instance est le corps lui-même).
* **`{}`** : sur une valeur en constructeur, retire le type résolu et garde la pile ; sur le
  nom (`set {}y $x`), lève le contrat et range la pile sans rien résoudre ; hors constructeur,
  le lecteur voit le contenu nu (type et pile effacés).
* **Nom de variable** : `set {zz}y 5` → `unknown type "zz"` ; `set {-v}y 5` → `local annotation
  {-v} cannot declare a variable` (plantage corrigé : `tp` NULL dans `TclSetAnnotatedCmd`).
* **`type cast T v`** : le résolveur d'un constructeur, sans variable.
* `type get` ne montre que le type résolu ; un type connu pas encore résolu est dans la pile
  (`note get {px}$x` → `px`). `TclAnnotResolve` lit une note de nom inconnu comme son contenu,
  et sans interpréteur (`Tcl_GetNumberFromObj(NULL, ...)`) toute annotation en attente (avant :
  plantage dans `TclTypeParse`).
* Tests : `t49_cast_constructeur.tcl` (dont les unités à paramètres fantômes). Sorties
  changées, voulues : t28 et t33 (liste des sous-commandes, `age` → `int`), t45 (`cast_refus` : plus de validation
  hors constructeur), t48 (`typee` : la note reste sur la pile ; `local` : une locale n'est ni
  type ni note).
* Limite : la marque `{}` posée hors constructeur voyage avec la valeur ; si celle-ci est rangée
  dans une liste puis relue par un constructeur, la pile réapparaît.

## maj.sh : sources de types copiées, patchs du noyau sans fuzz (18 octobre)

* Incident : `types-binaires-taille-dynamique.patch` n'ajoute que des lignes. Une fois
  `tclTypedVar.c` modifié par les patchs suivants, `patch -N --dry-run` le trouvait applicable
  avec du fuzz (décalage de 142 lignes) au lieu de « déjà appliqué », et l'appliquait une seconde
  fois : `CheckDynCounts` en double, compilation en échec (`redefinition`).
* Désormais les sources de types (`tclTypes*.{c,h}`, `tclAnnotObj.c`, `tclTypedVar.c`,
  `tclTypePath.c`, `tclTypeGeneric.c`, `tclTypeParse.c`, `tclVarRef.c`), livrées entières dans
  `typeparse/`, sont COPIÉES dans `generic/` (étape 2). Des patchs, seule la partie qui vise les
  fichiers du noyau est appliquée (étape 3), sans fuzz (`-F0`), « déjà appliqué » étant testé en
  premier (`patch -R --dry-run -F0`). Les patchs restent livrés entiers, pour l'historique.
* `maj.sh` se remplace lui-même à l'étape 1 : la dernière ligne (`main "$@"; exit $?`) est lue
  d'un coup, bash ne relit donc pas le nouveau fichier.
* Réparer un arbre où l'ancien `maj.sh` a doublé le patch : extraire d'abord le nouveau script,
  `unzip -o typeparse.zip typeparse/maj.sh`, puis `bash typeparse/maj.sh` ; il recopie
  `generic/tclTypedVar.c` et voit `tclProc.c` comme déjà patché.

## Règles de conversion de famille (patch types-binaires-convert-famille)

Après `types-binaires-cast-constructeur`. Ne touche que des sources de types (`tclTypes.c`,
`tclTypes.h`, `tclTypesInt.h`, `tclTypeGeneric.c`) : `maj.sh` les copie, le patch sert
d'historique. Test : `t50_convert_famille.tcl`.

    type def {grandeur({string}dim, {double}f = 1.0, {double}o = 0.0)} double
    type def mm   {grandeur(L, 0.001)}
    type def m    {grandeur(L)}
    type def degC {grandeur(Θ, 1.0, 273.15)}
    type convert grandeur grandeur {{x de vers} {
        if {$de(dim) ne $vers(dim)} {return -code continue}
        expr {($x * $de(f) + $de(o) - $vers(o)) / $vers(f)}
    }}
    set {mm}a 1500 ; set b {m}$a          ;# 1.5
    set c {kg}$a                          ;# unknown way to cast the value from mm to kg

* `type convert FROM TO lambda` : FROM et TO sont des types définis ou des FAMILLES (le nom
  d'un `type def` paramétré). Côté famille, la lambda reçoit en plus les paramètres de
  l'instance : `{x de vers}` (famille → famille), `{x de}` (famille → type), `{x vers}`
  (type → famille).
* Les paramètres sont une valeur d'un produit anonyme construit d'après la déclaration
  (`{{string}dim; {double}f; {double}o}`) : `$de(f)`, `type get $de`. Un paramètre `{type}T` ou
  `{cmd}c` y est un champ `string` ; un paramètre d'un autre type qu'int, double ou string aussi.
* `return -code continue` : la règle ne s'applique pas, la recherche continue (et finit, faute
  de mieux, par `unknown way`). Une erreur de la lambda remonte telle quelle.
* Ordre dans `TclTypeCast` : même type ; règle spécifique ; chaîne des bases ; variante ;
  **règle de famille, seulement entre deux instances différentes** (deux nominaux sur la même
  instance, `couple` et `energie`, n'en relèvent pas) ; conversion entre génériques ;
  conversions intégrées si un côté est structurel ; sinon `unknown way`.
* `TclType.family` / `familyArgs` : posés à l'instanciation d'un `type def` paramétré (pas d'un
  `type alias`, pas de `bitarray`), hérités par un nominal défini sur l'instance
  (`type def mm {grandeur(L, 0.001)}`). `TypeGeneric.paramsType` : le produit, construit à la
  première règle qui en a besoin.
* Les conversions restent explicites : `set {m}b $a` (a : mm) est refusé ; `set b {m}$a` ou
  `type cast m $a` convertissent.

## layout/filebinary.tcl : remplissage en octets (18 octobre)

`putPad`, le remplissage des chaînes de taille fixe, le terminateur NUL et le comblement avant
`at(...)` ajoutent maintenant `binary format x$n` au lieu de `string repeat \x00 $n`. Mêler un
tableau d'octets et une chaîne dans `append`, puis appeler `string length`, fait reconvertir toute
la sortie par Tcl 9 (y compris un tclsh d'origine) : l'encodage devenait quadratique (cstruct,
1000 mesures : 222 ms, 33 ms après correction ; 2000 mesures : 786 ms, 98 ms). Octets produits
inchangés ; tests et exemples identiques. Mesures complètes : `exemples/cstruct/LISEZMOI.md`.

## Codec C pour `type binary encode` (patch types-binaires-codec-c)

Après `types-binaires-convert-famille`. Ne touche que `tclTypes.c` (copié par `maj.sh` ; le
patch sert d'historique). Prototype : une voie rapide en C, essayée avant la couche Tcl
(`layout/filebinary.tcl`) ; dès qu'un cas sort de son domaine, elle rend la main
(`TCL_CONTINUE`) et la couche Tcl fait le travail et produit les messages d'erreur, comme avant.

Domaine couvert (les dispositions fixes, celles de `cstruct`) :

* scalaires entiers signés ou non de 1, 2, 4, 8 octets ; flottants de 4 et 8 octets ;
  boutisme du type ou de `-endian little|big` ;
* produits (remplissage avant chaque champ et en fin de produit, selon `-align
  packed|natural|2^k`) ;
* listes de taille fixe `list(3).T`, et `list($n).T` où `n` est un champ déjà écrit du produit
  englobant (la valeur de `n` doit valoir le nombre d'éléments, sinon couche Tcl et son message).

Hors domaine, donc couche Tcl : champs de bits, `at(...)`, liens, sommes balisées, chaînes,
tailles calculées par une expression, `-dedupe` et toute autre option, u64 au-delà de 2^63,
valeur non annotée ou annotée d'un autre type que celui demandé. `set ::tcl_typebinaryc 0`
désactive la voie C (comparaison, mise au point).

Vérifications : octets identiques à la couche Tcl en `natural`, `packed`, `-endian big -align
4` et `-align 2`, et identiques aux octets écrits par `cstruct.c` ; tests 27 OK (et les tests
sans `.out` inchangés) ; exemples identiques ; `cstruct/test.tcl` identique sous
AddressSanitizer, sans erreur.

Mesures (cstruct, `-align natural`, µs par encodage) :

| n | couche Tcl | codec C | rapport |
|---|---|---|---|
| 1 000 | 31 000 | 80 | × 380 |
| 10 000 | 333 000 | 1 300 | × 250 |

`binary format` écrit à la main (Tcl classique, sans contrôle) : 330 µs pour 1 000 mesures ; le
codec C, qui contrôle en plus le type, est 4 × plus rapide. Restent à faire : le décodage en C
(même domaine), mettre en cache le type analysé par `TclTypeParse` (refait à chaque appel) et
éviter `Tcl_ListObjGetElements` sur les listes abstraites annotées.

## Codec C pour `type binary decode` (patch types-binaires-codec-c-decode)

Après `types-binaires-codec-c`. Touche `tclTypes.c`, `tclTypes.h`, `tclAnnotObj.c` (sources de
types, copiées par `maj.sh`). Même domaine que l'encodeur (dispositions fixes), avec un
résultat de type produit ; options `-offset`, `-endian`, `-align`, `-strictpad`,
`-linkdepth` (sans effet sans lien) et `-consumed`. Tout le reste, et toute erreur (données
tronquées, remplissage non nul sous `-strictpad`, taille absurde), passe à la couche Tcl, qui
donne ses messages. Le décodage n'a d'effet qu'en cas de succès (`-consumed` compris).

La valeur produite a exactement la forme de celle de la couche Tcl (comparée par ses
représentations internes, pas seulement son texte) : scalaires nus, listes nues, produits
annotés de leur type, sauf un produit valeur d'un champ, rendu nu comme le fait le
constructeur. Deux fonctions sont ajoutées dans `tclAnnotObj.c` : `TclTypeRefFor` (référence
de type, gardée pour toute une série de valeurs) et `TclNewAnnotatedOwn` (valeur typée qui
prend son contenu, sans copie).

Test : `t51_codec_c.tcl` fait chaque cas deux fois (couche Tcl, voie C) et compare octets,
valeur, types des parties, `-consumed` et messages d'erreur. Tests, exemples et
`cstruct/test.tcl` identiques avec et sans la voie C ; sous AddressSanitizer, sans erreur ;
mémoire stable sur 200 décodages de 10 000 mesures.

Mesures (cstruct, 10 000 mesures, `-align natural`) : décodage 3,0 à 3,7 ms en C, contre
485 ms par la couche Tcl (× 130 à 160) et 7,3 à 10,5 ms par `binary scan` écrit à la main.

Profil du décodage : 40 % du temps est la libération du résultat précédent ;
`FreeAnnotated` y cherche chaque valeur annotée dans la table des cellules « soi-même »
(`SelfCell`), dès que cette table n'est pas vide. Un drapeau sur la valeur éviterait cette
recherche, pour toutes les valeurs annotées et pas seulement ici.

### layout/filebinary.tcl : `typed` (résultat d'un type non produit)

`type binary decode {list(2).u8} ...` échouait (`expected integer but got "1 2"`) : `typed`
passait la liste en UN argument à `set {T}V`, qui en faisait un seul élément, et par son
texte, ce qui perdait le type des éléments. La liste est maintenant passée élément par
élément, par variable. Seule la sortie de `t51` (cas ajoutés) en dépend ; tests et exemples
identiques.

## Constructeur par chemin et lecture imbriquée (patch types-chemins-construction)

Après `types-binaires-codec-c-decode`. Touche `tclTypePath.c`, `tclTypedVar.c`, `tclTypes.h`
(sources de types, copiées par `maj.sh`). Répond à l'ambiguïté de la notation
positionnelle/nom-valeur : le choix des champs se lit dans le SOURCE, plus dans les données.

    type def rect {{{int}x; {int}y}A ; {{int}x; {int}y}B }
    set {rect}R(A.x,A.y,B.x,B.y) 1 2 3 4          ;# une valeur par feuille
    set {rect}R((A,B).(x,y))     1 2 3 4          ;# idem (produit de groupes)
    set {rect}R(A.(x,y),B.(x,y)) {1 2} {3 4}      ;# une valeur par élément du groupe
    set {rect}R((A,B).(x,y))     {{1 2} {3 4}}    ;# une valeur pour tout le chemin
    set {paire}p(age) 12                          ;# les autres champs : leur défaut
    set R((A,B).(x,y))                            ;# lecture : {1 2} {3 4}

* **Forme d'un chemin.** L'ensemble de chemins compilé porte un arbre : `,` fait un groupe,
  les parenthèses le ferment (`(a,b),c` donne `{{a b} c}`), `.` remplace chaque feuille de
  gauche par la forme de droite. C'est le modèle de la page « A better way to do indexation ».
* **Lecture imbriquée.** Une lecture multiple rend des listes imbriquées selon la forme :
  `R((A,B).(x,y))` donne `{1 2} {3 4}` (avant : `1 2 3 4`). Un intervalle `a:b` est un
  sous-groupe : `L(0:2,4)` donne `{10 20 30} 50` (avant : `10 20 30 50`, sortie de
  `t5_index` modifiée d'autant). Limite : la taille d'un intervalle n'est connue qu'à la
  lecture, donc `(0:1).(x,y)` rend la colonne des x puis celle des y.
* **Répartition des valeurs** (écriture et construction), par leur NOMBRE seulement : une par
  feuille, une par élément du groupe de tête, ou une seule pour tout le chemin ; chaque valeur
  a la forme de ce que sa lecture rendrait. Les nombres ne coïncident que quand les lectures
  coïncident : aucune ambiguïté. `set R(chemin) [set R(chemin)]` marche toujours.
* **Construction.** `set {T}R(chemin) v...` (T produit) groupe les chemins par champ ; un
  groupe qui descend construit le produit du champ ; chaque niveau passe par le constructeur
  en nom/valeur imposé (`TclBuildProductNamed`, sans essai positionnel) : défauts, contrôles,
  « field "y" of … has no value and no default », « unknown field », « assigned more than
  once », champ intermédiaire qui n'est pas un produit, pas d'intervalle ni d'étiquette.
* **Espaces** : permis dans `{T}R(chemin)` (mot annoté) et dans `$R(...)`, `${R(...)}` ; dans
  un mot nu non annoté `set R(A.x, A.y) …`, Tcl coupe aux espaces : écrire
  `set "R(A.x, A.y)" …` ou sans espaces. Voir `index-chemins-noyau.patch` ci-dessous.

Test : `t52_constructeur_chemin.tcl` (+ `.out`). Tests et exemples identiques sauf
`t5_index` (ci-dessus) ; AddressSanitizer sans erreur ni fuite dans le nouveau code ; mémoire
stable sur 200 000 constructions.

## Opérateur de dépliage `*` dans les chemins (patch types-chemins-depliage)

Après `types-chemins-construction`. Touche `tclTypePath.c`. `*X` fond le groupe (ou l'intervalle) X
dans le groupe qui le contient ; précédence entre « , » et « . » (`*A.(x,y)` déplie
`A.(x,y)` en entier) :

    set {list.int}L 10 20 30 40 50
    set L(0:2,4)            ;# {10 20 30} 50
    set L(*0:2,4)           ;# 10 20 30 50
    set R(*A.(x,y),B.x)     ;# 1 2 3
    set R((A,B).*(x,y))     ;# 1 2 3 4
    set {rect}Q((A,B).*(x,y)) {5 6 7 8}   ;# construction : une valeur, à plat

Le dépliage change la forme, donc aussi le nombre d'éléments que compte la répartition des
valeurs. À la racine, sans groupe parent, `*` n'a pas d'effet. `1*2`, `*` seul : erreurs
de syntaxe. Test : `t52_constructeur_chemin.tcl` (cas ajoutés).

## Index de `$nom(...)` et valeurs substituées atomiques (patchs index-chemins-noyau, types-chemins-atomes)

Après `types-chemins-depliage`. `index-chemins-noyau.patch` est un patch du NOYAU
(`tcl.h`, `tclParse.c`, `tclCompile.c/.h`, `tclCompCmds.c`, `tclExecute.c`, `tclVar.c`,
`tclTest.c`), appliqué par `maj.sh` sans fuzz ; `types-chemins-atomes.patch` touche
`tclTypePath.c`, `tclTypes.h`, `tclTypedVar.c` (copiés par `maj.sh`, le patch sert
d'historique). `tcl.h` change : tout est recompilé.

**1. `Tcl_ParseVarIndex` et `TCL_TOKEN_INDEX` (tclParse.c).** `Tcl_ParseVarName`, sur la
`(` qui suit un nom de variable, appelle `TclParseVarIndex` : grammaire de l'index jusqu'à
la `)` équilibrée — parenthèses imbriquées, étiquettes `"..."` appariées (les parenthèses y
sont du texte), substitutions `$x`, `[cmd]`, `[(expr)]`, antislashs ; accolades refusées.
Si l'index n'est pas bien formé selon cette grammaire, REPLI sur la règle de Tcl 9, avec ses
messages : dans `"c $dd("`, le `"` ferme le mot et `info complete` reste vrai. Seulement
quand la syntaxe étendue sert, les composants sont enveloppés dans un jeton
`TCL_TOKEN_INDEX` (1024, tcl.h ; « index » dans `testparser`) ; un index valide en Tcl 9 garde
exactement ses jetons. Les mots nus ne changent pas : `puts a(b c)` reste deux mots.

    list $R(A.(x,y)) $R((A,B).(x, y))   "<$L(0,"|",1)>"   $tab(b(c))

**2. Valeurs substituées atomiques.** Une valeur substituée dans l'index est UNE feuille du
chemin, jamais relue comme un chemin. L'index qui en contient est un objet « pathindex » :
sa chaîne est l'index (un tableau ordinaire ne voit qu'elle), sa représentation interne la
liste des portées substituées. Produit par la nouvelle instruction `indexConcat` (compilé :
`TclCompileIndexTokens`, utilisé par `TclCompileVarSubst` et `TclPushVarName`) et par
`TclSubstTokens` (non compilé) ; lu par le parseur de chemins.

    set k file.txt ; $D($k)          ;# la clé « file.txt » (avant : D.file.txt)
    set n 1 ; $D(f_$n)               ;# collée à du texte, la valeur prolonge le nom
    set k A,B ; $R($k.x)             ;# rect has no field "A,B"
    set p {[exec …]} ; $L($p)        ;# rien n'est exécuté : bad index "[exec …]"
    set idx {0 2} ; $L(*$idx)        ;# * déplie une valeur liste : 10 30

La DOUBLE SUBSTITUTION disparaît : avant, une donnée contenant `[script]` était exécutée par
le parseur de chemins. Limite : l'atomicité suit les jetons, donc `$R(...)` et `set R(...) v`
compilé ; une écriture multiple `set R($k.x,$k.y) 1 2` et le constructeur `set {T}R(...)`
reçoivent une chaîne déjà substituée (utiliser `'$k'` pour forcer une clé).

**3. Le chemin ne substitue plus rien.** Même règle qu'un tableau : `${a($k)}` et
`${R($k.x)}` sont littéraux. Dans un chemin entre accolades ou dans `${...}`, `$` et `[`
donnent l'erreur « a path does not substitute "$": Tcl substitutes $x and [cmd] in
$name(...) and in bare words, not inside braces or ${...} ». Les étiquettes sont
littérales. Un chemin construit dans une variable se lit en NOMMANT la variable avec
lui : `set ref trame($chemin); set $ref` (exemple `reseau_couches.tcl`, adapté).
`t5_index`, `t6_substitutions` réécrits en conséquence.

**4. `${R(chemin)}`.** `Tcl_ObjGetVar2` et `INST_LOAD_STK` : quand le nom entier porte
l'index (part2 absent) et que la variable est un scalaire typé, le chemin littéral est lu ;
sinon le message de Tcl est inchangé. `${R(A.x, B.y)}`, `"<${L(0,"|",1)}>"`.

**5. Mot annoté avec espaces.** `{T}nom(...)` va jusqu'à la parenthèse équilibrée, espaces
et tabulations compris, sur une ligne : `set {rect}R(A.x, A.y, B) 1 2 {3 4}`. Tcl d'origine
refuse tout mot `{T}suite` : aucun script valide ne change de sens. Mots nus non annotés :
inchangés.

**Vérifications.** Tests de Tcl `parse`, `parseExpr`, `parseOld`, `subst` (avec `tcltest`,
257 tests de `testparser`), `var`, `compile`, `set`, `upvar`, `basic`, `execute`, `incr`,
`append`, `lset`, `dict`, `info` : résultats identiques à la base. Équivalence avec un
Tcl 9 d'origine sur 18 000 cas générés (`$z(…)`, `"<$z(…)>"`, `set z(…)`, et
`info complete`) : aucun résultat valide changé ; seules des erreurs deviennent autre chose
(`a""end)[` : l'index `a""end` est valide, le `[` qui suit rend la commande incomplète).
Tests du projet 30 OK ; AddressSanitizer sans erreur ; mémoire stable.

**Fuites corrigées au passage** (elles existaient en v8) : `Tcl_DictObjPut` ne garde pas la
clé qu'on lui passe quand elle existe déjà. L'écriture `set D(a) 3` d'un dictionnaire typé
(`SetIn`) et la construction avec clés en double (`BuildDict`) perdaient un objet à chaque
fois (~75 octets ; 31 Mo pour 200 000 constructions) : la clé est maintenant rendue.

## types-produit-etiquettes.patch  (v13, à appliquer après types-chemins-atomes.patch)

Sources de types seulement (`tclTypedVar.c`, `tclAnnotObj.c`, `tclTypes.h`, livrées entières
dans `typeparse/`). **La forme nom/valeur nue d'un produit est supprimée**, et les champs se
nomment par **étiquette** :

    type def paire {{string}nom; {int}age ?= 0}
    set {paire}p {nom}jean {age}12      ;# jean 12
    set {paire}p {age}13 {nom}paul      ;# ordre libre
    set {paire}p {nom}zoe               ;# zoe 0 (défaut)
    set {paire}p jean 14                ;# positionnel, inchangé
    set {paire}p(age,nom) 15 lea        ;# chemin, inchangé

* **Constructeur** (`BuildProductEx`) : copie d'un produit du même type (1 argument),
  `{T/champ}valeur`, *n* valeurs pour *n* champs = positionnel, 0 argument = tous les
  défauts, construction nommée interne (chemin, étiquettes). Tout le reste :
  « wrong # args: T needs n values; to name fields (the others take their default), write
  {field}value or set {T}var(field,...) value... ». L'essai des deux lectures et l'erreur
  « ambiguous arguments » disparaissent.
* **Étiquettes** (`TclSetAnnotatedCmd`) : pour un produit, l'annotation en attente la plus
  récente de chaque argument est comparée aux noms de champs ; le contexte du produit passe
  avant les types globaux (`type def age int` ne change rien). Tous étiquetés : la valeur
  sans son étiquette (`TclAnnotPopTop`) est résolue dans le contexte du type du champ, puis
  `TclBuildProductNamed` (doublons, champs sans défaut : messages habituels). Aucun :
  positionnel. Mélange : « can't mix values named by a field annotation ({field}value) and
  positional values in a T constructor » ; une annotation inconnue à côté d'étiquettes :
  « unknown field "x" in T ».
* Une valeur qui porte son étiquette en variable compte : `set v {age}21` puis
  `set {paire}p {nom}max $v`. `{age}$w` avec `w` = `{mm}12` : l'étiquette est la plus
  récente, `mm` reste une note.
* **Usages convertis** : décodeur de `layout/filebinary.tcl` (produit et défaut d'un lien :
  construction par chemin `set {T}V(c1,c2,...) $fv0 $fv1 ...`), `spaceMake` (étiquettes),
  exemples (`png`, `gif`, `elf`, `pe`, `executable`, `complexes`, `reseau_couches`,
  `cstruct`, …) et tests. `t23_ambiguite_produit` réécrit (avec `.out`) : l'ancien piège
  `set {png}p chunks {a b}` est désormais positionnel, sans erreur ni devinette. Nouveau
  `t54_etiquettes_champ`.

**Vérifications.** Tests du projet 32 OK (dont t23 et t54 nouveaux avec `.out`), les autres
sans erreur ; sorties des exemples identiques à la v8 sauf les messages d'erreur attendus
(et ce qui dépend du binaire ELF lu) ; AddressSanitizer sans erreur ; mémoire stable sur
1 000 000 de constructions étiquetées ; tests de Tcl `set`, `var`, `dict`, `info`, `compile`
identiques à la base.

## v14 — contrat par le nom (20 octobre 2026)

Sources de types livrées entières : `tclTypedVar.c`, `tclTypes.c`, `tclTypes.h`, `tclAnnotObj.c`.
Patch noyau : `contrat-par-nom.patch` (`tclInt.h`, `tclVar.c`, `tclExecute.c`).

- Plus d'adoption : une variable non déclarée reçoit une valeur typée, jamais de contrat.
  Bit `VAR_CONTRACT`, posé seulement par une déclaration (`set {T}v`, `x is T = v`).
- Déclaration dans toute commande qui écrit : `lappend {list}M x`, `lset {T}M`, `incr {int}n`,
  `dict set {dict.int}D`… redéclarent la variable dans `TclObjLookupVarEx` (comme `set {T}M $M`).
- Une modification est un calcul : sans contrat, `lappend`, `lset`, `incr`… rendent une valeur
  ordinaire et n'échouent jamais à cause du type de la valeur. Sous contrat, le résultat est
  vérifié au rangement et jamais modifié en place : un refus laisse la variable intacte.
- Tests : `t19` (variable de boucle libre après la boucle), `t48` (`lset` sur une copie),
  `t51` (valeur incohérente fabriquée par un cast) mis à jour.

## v15 — collections et éléments (20 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypePath.c`, `tclTypes.c`. Patch noyau : `elements-atomiques.patch` (`tclCompExpr.c`).

- Règle B : seules les collections (`list`, `dict`) se déplient dans la vue liste (`llength`, `lindex`,
  `foreach`, `lassign`, `{*}`). Un scalaire, un produit, un lien est UN élément ; une somme prend
  la nature de sa variante active. `llength $P` vaut 1 pour un `Point`.
- Chemin `*` seul : toutes les parties dans l'ordre (champs d'un produit, éléments d'une liste,
  valeurs d'un dict) : `$P(*)`, `{*}$P(*)`, `$T(*.y)`. Lecture seule.
- Une lecture multiple de types différents rend une `list.any` (chaque élément garde son type).
- `(x,y) = $P` dans expr lit le contenu (les champs), y compris imbriqué : `((a,b),(c,d)) = $T`.
- `::tcl::unsupported::content V` : contenu profond d'une valeur annotée (champs, éléments décodés
  rendus bruts) ; sert au tuple et à l'exemple `cstruct` (voie objet), à recompiler.
- Exemples réécrits : `complexes.tcl`, `complexes_tip759.tcl` (`lassign $a(*) …`), `arbre_graphe.tcl`
  (`$t(value)`, `$t(children)`), `hypergraphe.tcl` ; tests `t10`, `t22`, `t30`, `t51`, `t52`.

### v15b — cast d'un produit vers une collection (22 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypes.c`, `tclTypes.h`. Patch noyau : `cast-collection.patch` (`tclParse.c`), après `elements-atomiques.patch`.

- Cast de base de tout produit vers une collection : `{list}$p` rend la liste de ses champs, nus ;
  `{list.any}$p` les rend annotés de leur type (comme `$p(*)`) ; `{list.T}$p`, `{list(N).T}$p`
  les valident ; `{dict}$p`, `{dict.any}$p`, `{dict.T}$p` rendent le dict nom -> champ. Une somme part
  de sa variante active. La chaîne ne change pas.
- Liste nominale -> liste structurelle (et dict -> dict) : `polygone` -> `list.point`, `list(4).point`,
  `list` (éléments nus) ; deux nominaux sans lien restent refusés.
- `{list}$p` sur une valeur typée est un cast immédiat, au moment de l'annotation (`::tcl::annotate`
  et `TclSubstTokens`) : `foreach {x y} {list}$p`, `lassign {list}$p x y`, `dict for {k v} {dict}$p`.
  Un nom inconnu reste une note, comme avant.
- Test `t55_cast_collection`. Tests du projet, exemples et tests de Tcl `parse`, `subst`, `list`,
  `lassign`, `foreach`, `dict` : identiques à la v15.

### v15c — conversions EIAS (23 octobre 2026)

Source de types : `tclAnnotObj.c`. Patch noyau : `eias-string-is.patch` (`tclCmdMZ.c`), après `cast-collection.patch`.

- Cause : les conversions du noyau (`Tcl_GetDoubleFromObj`, `Tcl_GetIntFromObj`, nombres de `expr`…)
  passent par `TclAnnotUnwrap`, qui décidait selon le GENRE du type (`KindAllows`) et non selon la
  chaîne : une énumération `{"3.14159"}`, un `{string}` qui vaut `12`, un produit `{{int}i}` étaient
  refusés comme nombres (`cannot use non-numeric string`, `can't use pi value as floating-point number`).
- Une valeur de genre chaîne (string, littéral d'énumération, nominal sur string) se lit comme un nombre
  si son texte en est un ; sinon le message habituel de Tcl.
- Un produit d'UN SEUL champ se lit comme ce champ pour les conversions scalaires (nombre, entier,
  flottant, booléen), y compris imbriqué. La vue liste garde la règle B (`llength` vaut 1).
- `string is` juge la chaîne, quel que soit le type (`string is list $P` vaut 1 pour un point).
- Inchangé : un produit de plusieurs champs, une liste ou un dict restent refusés comme nombres ; une
  écriture sous contrat reste validée (`incr` d'une énumération hors de ses variantes : erreur).
- Test `t56_eias_conversions`. Tests du projet et exemples identiques ; tests de Tcl `expr`,
  `expr-old`, `string`, `stringObj`, `incr`, `obj`, `parse`, `subst`, `list`, `lassign`, `foreach`,
  `dict` : 5110 tests, mêmes résultats que la base.

### v15d — somme choisie par un champ, S($champ) (23 octobre 2026)

Sources de types : `tclTypes.c`, `tclTypes.h`, `tclTypePath.c`, `tclTypedVar.c`, `tclAnnotObj.c`. Pas de patch noyau.

- Cause : le décodeur choisissait la bonne variante, mais un produit range ses champs nus ; à la
  relecture (`$r(corps)`, validation du produit, construction), la variante d'un champ `corps($genre)`
  était redevinée d'après la forme de la valeur, sans regarder `genre` : `ambiguous variant` quand
  deux variantes ont la même forme (`{u8; u8}`), ou pire, la mauvaise variante en silence
  (`3 {10 11}` lu en variante 1 dans `t35`).
- `TclTypeTagVariantFrom` / `TclTypeTagVariant` (`tclTypes.c`) : la variante dont le nom est la valeur
  du champ sélecteur (comparaison de chaînes, puis numérique). Utilisée par la validation des produits,
  la lecture et l'écriture par chemin (`WrapSlotHint`, `tclTypePath.c`) et la construction
  (`TclTypedConformHint`, `tclTypedVar.c`). Construction nom/valeur en deux passes : le sélecteur peut
  être donné après le champ qu'il choisit.
- Changer le sélecteur par chemin revalide le champ selon la nouvelle variante.
- `TclTypeTagCheck` : une valeur qui porte elle-même une variante (`{4}{9 1}`, ou une valeur typée
  `c_pwm`) doit concorder avec le sélecteur, sinon `selector genre is 1 but field corps of req holds
  variant 4 of corps($genre)` dès la construction (avant : à l'encodage, ou relu en silence dans
  l'autre variante).
- `ClassifyAnnot` et le cast vers une collection sauvent et restaurent tout l'état de l'interpréteur
  (`Tcl_SaveInterpState`) : une analyse de type ratée ne laisse plus d'`errorInfo` (`{1}$p` laissait
  « unknown type "1" », qui remplaçait le message d'une erreur suivante au niveau global).
- Tests : nouveau `t57_selecteur` ; `t35` (variante `.3` au lieu de `.1`, refus à la construction) et
  `t37` (même message, sans le préfixe `type binary:`) régénérés. Tests de Tcl (22 fichiers, 6931
  tests) : mêmes résultats que la base.

### v15e — incr, append, lappend, dict set par chemin (23 octobre 2026)

Sources de types : `tclTypePath.c`, `tclTypes.h`. Patch noyau : `chemins-modification.patch`
(`tclVar.c`, `tclExecute.c`), après `eias-string-is.patch`.

- Cause : seuls `Tcl_ObjGetVar2`, `Tcl_ObjSetVar2` et les instructions de lecture et d'écriture
  d'élément connaissaient les chemins. `incr v(age)`, `append v(nom) X`, `lappend v(notes) 3`,
  `dict set v(d) k 1` cherchaient un élément de tableau et échouaient (`variable isn't array`),
  partout. (Le bug noté « set v(age) dans une procédure » n'existait plus depuis la v13.)
- `TclTypedVarModifyElementVar` / `TclTypedVarModifyElement` (`tclTypePath.c`) : lire la partie par
  chemin, la modifier (ajout de texte, d'éléments, incrément), l'écrire par chemin : le contrat et le
  type de la partie sont vérifiés comme pour `set v(age) ...` (`lappend c(notes) x` sur un
  `list.int` : `expected integer but got "x"`).
- Branché dans les commandes (`TclIncrObjVar2`, `append`, `lappend`, `Tcl_ObjSetVar2` avec
  `TCL_APPEND_VALUE` / `TCL_LIST_ELEMENT`, et `Tcl_ObjSetVar2` sur un nom `v(chemin)` en un mot, pour
  `dict set`) et dans les instructions compilées (`INST_INCR_ARRAY*`, `INST_INCR_*_STK`,
  `INST_APPEND_ARRAY*`, `INST_LAPPEND_ARRAY*`, `INST_LAPPEND_LIST_ARRAY*`) : même comportement
  compilé ou non.
- Les vrais tableaux et les variables non typées ne changent pas.
- Test `t58_modif_chemin`.

**Vérification de v15b à v15e, refaite contre une vraie v15.** L'arbre de référence de mes comparaisons
précédentes compilait, par son Makefile copié, les sources de l'arbre de travail : il ne servait pas de
référence. Refait contre une v15 recompilée depuis ses propres sources : tests du projet et exemples
identiques hormis les écarts attendus (`t35`, `t37`, nouveaux `t55` à `t58`, exemples qui lisent le
`tclsh` lui-même, temps de `bench_matrices`) ; 29 fichiers de tests de Tcl (7542 tests) : mêmes
échecs, test par test.

### v15f — un nominal de collection entre dans sa base (23 octobre 2026)

Source de types : `tclTypes.c`. Pas de patch noyau.

- État avant : depuis la v15b, les casts explicites marchaient (`type cast list.point $P`,
  `{list.point}$P`), et l'affectation d'une variable aussi (`set {list.point}L $P`, par la règle de
  dépliage). Restait le champ d'un produit : `set {polyC}c 4 $P` avec `{list($n).point}pts` donnait
  `type mismatch: expected list($n)<point> but got polygone`.
- Cause : `TclTypeEnters` suit la chaîne `under` d'un nominal, qui n'existe que pour un nominal de
  scalaire (`px` -> `int`). Un `type def polygone list.point` n'en a pas : sa base, sa propre
  structure, était invisible.
- Correction : un nominal de liste ou de dict entre dans une collection STRUCTURELLE de même genre
  dont les éléments l'acceptent (`list.point`, `list(4).point`, `list($n).point`, `list`) ; le nombre
  d'éléments est vérifié ensuite. Deux nominaux restent distincts (`nuage` refuse un `polygone`),
  et deux tailles fixes différentes aussi (`list(4).point` refuse un `list(3).point` nominal).
- `geometrie/geo_c.tcl` garde son passage par le contenu, pour une autre raison : `point` et `pointC`
  sont deux nominaux distincts (commentaire ajouté).
- Test `t59_nominal_base`.

### v15g — performances de l'étape annotée (23 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypes.h`, `tclTypePath.c`. Pas de patch noyau.

Mesuré avec `exemples/geometrie/bench_parties.tcl` (polygone de 10 000 points) et callgrind. Avant :
l'aire annotée prenait 50,9 ms contre 4,0 ms en Tcl nu ; la lecture `$a(x)` coûtait environ 1 µs,
la redéclaration `P is polygone = $p` 4 µs (négligeable).

- Lecture par chemin d'un seul nom (`$a(x)`, `$L(3)`) : un seul pas, sans compiler l'index
  (`CompileIndex` faisait 21 % du temps).
- Typeref mis en cache dans le descripteur de type (`refCache`) : plus de clé `snprintf` ni de
  hachage à chaque valeur créée (13 %) ; les éléments enveloppés par `lindex` le partagent aussi.
- `TclAnnotUnwrap` : un scalaire typé sans note (int, double, string) donne son contenu sans
  résolution (les opérandes de `expr`).
- `TclAnnotSettle` : rien à faire pour une valeur au type résolu et sans note (la plupart des
  affectations `a = lindex ...`).
- Libération : la table des cases d'auto-élément n'est consultée que si une case a été créée.
- Lecture d'une partie : le contenu est partagé au lieu d'être copié (une valeur est immuable ; qui
  la modifie travaille sur une copie).

| polygone de 10 000 points (µs) | v15 | v15g |
|---|---:|---:|
| aire annotée (Tcl nu : environ 4 000) | 50 867 | 14 110 |
| `$a(x)` + `$a(y)` sur 10 000 points | 23 241 | 6 117 |
| `lindex` sur 10 000 points typés | 3 086 | 2 166 |
| `foreach` + chemins | 22 395 | 5 611 |

`geometrie/bench.tcl`, étape 2 : aire 39,8 -> 15,7 ms, englobant 36,1 -> 11,8 ms, dedans_tous
841 -> 314 ms, Bézier 149 -> 99 ms, périmètre 254 -> 202 ms (dominé par les appels de procédures
typées : `geo::distance` -> `geo::vec`, avec leurs déclarations ; prochaine cible).

Vérifié contre la v15 : tests du projet, exemples (dont `cstruct`, `arduino`, `geometrie/verifier.tcl`)
identiques ; 23 fichiers de tests de Tcl (6615 tests), mêmes échecs ; valgrind sans erreur sur
`geometrie.tcl`, `t22`, `t30`, `t52`, `t55`, `t57`, `t58`.

### v15h — construction par chemin d'une liste ou d'un dict (23 octobre 2026)

Sources de types : `tclTypePath.c`, `tclTypedVar.c`. Pas de patch noyau.

- Cause : la construction par chemin (`set {T}v(a,b) x y`) n'existait que pour les produits. Pour
  tout autre type, le nom `AB(0,1)` partait dans le chemin des tableaux : Tcl créait le tableau `AB`,
  puis échouait (`no such element in array`), et le `set {segment}AB $A $B` suivant donnait
  `typed variables must be scalars`.
- Liste : construite par ses indices, tous de 0 à N-1, dans un ordre quelconque (une liste n'a pas
  de défaut) : `set {segment}AB(0,1) $A $B`, `set {segment}S(1,0) ...`, chemins profonds
  `S(0.x,0.y,1.x,1.y) 1 2 3 4`. Trou, doublon, nom qui n'est pas un indice : message clair.
- Dict : construit par ses clés : `set {dict.int}D(a,b) 1 2`.
- Autre type (scalaire...) : `set {int}A(k) 5` refusé AVANT toute recherche de variable, rien n'est
  créé : `a typed variable is a scalar, not an array element; a constructor path (k) names fields of
  products, indices of lists or keys of dicts, and int is none of these`.
- Tests : nouveau `t60_construction_liste` ; `t52` régénéré (message élargi aux listes et dicts).

### v15i — `set` à un seul argument et nom substitué (23 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypes.h`. Patch noyau : `set-nom-substitue.patch`
(`tclVar.c`), après `chemins-modification.patch`.

- Le cas noté au planning (`set $r`, `$r` un lien `var<int>`) ne se reproduisait plus depuis la v13 :
  il lit bien `::A`. Restait un cas voisin : `set $nm` avec `nm` qui vaut `{mm}n` (une note) donnait
  `unknown type "mm"` : le nom substitué était pris pour une déclaration, par `set` (constructeur) et
  par la redéclaration de la v14 dans `TclObjLookupVarEx`.
- Règle : seule une annotation ÉCRITE dans le source déclare (`set {pt}p` construit avec les défauts,
  `lappend {list}M x` redéclare). Un `set` à un seul argument dont le nom substitué porte un type ou
  des notes lit ; une lecture (`"read"`) par un tel nom ne redéclare rien.
- `TclAnnotIsSourceRaw` (`tclAnnotObj.c`) : l'annotation est un texte de type brut, pas encore résolu.
- Inchangé : `set {rect}Q(A, $k) ...` (annotation dans le source, suffixe substitué) construit
  toujours ; `set $nm 9` écrit.
- Test `t61_set_nom_substitue`.

### Liens `var` : vérification du 23 octobre

- `lset L 1 C` et `lappend L C` rangent bien le nom canonique (`::C`) depuis la v14 ; `lappend L 5`
  range `::5`, comme la construction (`5` est un nom de variable Tcl valide) ; un nom vide est refusé.
- Lecture d'un lien seul documentée dans `doc/ANNOTATIONS.fr.md` (§ 5.3) ; limite notée : un lien vers
  une variable locale (`frame:1:x`) se suit par chemin, pas par `set $r`.
- Test `t62_liens_ecriture`.

### v15j — `;` et `,` mêlés (23 octobre 2026)

Source de types : `tclTypeParse.c`. Pas de patch noyau.

- Avant : `{int}a; {int}b, {string}c` et `{int}a, {int}b; {string}c` étaient acceptés et donnaient
  un champ sans nom (une somme anonyme, lue seulement par son numéro), avec un regroupement différent
  selon l'ordre ; `{int}a; {{int}b, {string}c}` aussi, alors que `{int}a; {int}` était refusé.
- Maintenant : `;` et `,` au même niveau sont refusés (`mixing ";" and "," at the same level: group
  and name the inner part, as {int}a; {{int}b, {string}c}u, or define it with type def`) ; dans un
  produit, un groupe sans nom est refusé comme tout champ sans nom. `SumToField` (la somme devenue
  champ anonyme) est retirée.
- Inchangé (décision du 23 octobre) : une somme garde ses variantes anonymes (`{int}, {string}`,
  `{{int}a; {int}b}, {string}c`).
- Test `t63_separateurs`. Aucun test ni exemple du projet n'utilisait les formes refusées.

### v15k — lire une variante inactive (23 octobre 2026)

Source de types : `tclTypePath.c`. Pas de patch noyau.

- Avant : `$v(s)` sur un `S` dont la variante courante est `i` tentait de caster la SOMME vers
  `string` : `unknown way to cast the value from S to string`.
- La règle (lire une autre variante = cast explicite) part maintenant de la valeur de la variante
  COURANTE : `{i}5` lu par `$v(s)` donne `5`, de type `string`. Sans cast possible :
  `the current variant of U is "n", not "p", and its value "3" can't be read as pt`.
- Écrire dans une partie d'une variante inactive (`set u(p.x) 1`) : `the current variant of U is "n",
  not "p": to change the variant, write the whole value ({p}...)`. Écrire la variante entière
  (`set v(s) abc`) change la variante, comme avant.
- Test `t64_variante_inactive`.

### v15l — étiquette du champ d'un autre produit (23 octobre 2026)

Source de types : `tclTypedVar.c`. Pas de patch noyau.

- Avant : `set {paire}s {aut.nom}x` donnait `wrong # args: paire needs 2 values…` ; avec
  toutes les valeurs étiquetées d'un autre produit (`{aut.nom}x {aut.age}3`), elles étaient prises
  par position, sans rien dire (`x 3`).
- Maintenant : `aut.nom names a field of aut, not of paire`, que l'étiquette étrangère soit seule,
  mêlée à des étiquettes de `paire` (`{aut.nom}x {n}3`) ou partout. Champ inexistant dans l'autre
  produit : `aut.zz: aut has no field "zz", and the value being built is a paire`.
- Inchangé : `{nom}x {n}3`, `{paire/nom}x {paire/n}3`, `x 3`.
- Tests : `t65_champ_etranger` ; `t24_produit_champ.out` régénéré (ligne 7 : le nouveau message).
- Exemple `niveau2.tcl` : le refus « selector type is 2 but … variant 1 » a lieu dès la construction
  (depuis la correction du sélecteur `S($champ)`) ; le `catch` entoure maintenant le `set`.

### v15m — variantes de même forme (23 octobre 2026)

Sources de types : `tclTypes.c`, `tclTypes.h`, `tclTypedVar.c`, `tclTypePath.c`, `tclAnnotObj.c`. Pas de patch noyau.

- Avant : `set {A}v 5` avec `A = {int}i, {int}j` prenait `i` sans rien dire. Pire, une variante choisie
  (`{j}5`) se perdait dans une liste (`set {list.A}L $v`), un produit (`set {R}r $v 1`), une
  modification (`incr v`, `set v 8`, `lset`, `set L(0) …`) et dans `type cast A {j}5` : relue `A/i`.
- Déduction (`ValidateG`, `tclTypes.c`) : parmi les variantes qui acceptent la valeur, celles qu'aucune
  autre ne bat (strictement plus spécifique). Une seule : c'est elle (`{int}i, {string}s` : `5` donne
  `i`, comme avant). Plusieurs : `value "5" fits variants i and j of A equally: write {i}5`, et
  `set` ajoute `, or set {A}v(i) 5` avec le nom de la variable. Variantes anonymes : `#1 (int) and
  #2 (int) … name the variants to choose one`. Code d'erreur `TCL TYPE AMBIGUOUS A i`.
- La variante survit : une partie de liste ou de produit dont le contenu ne redit pas la variante
  (`TclTypeSumNeedsTag`) garde son annotation, que la validation relit déjà (`TclTypedConformHint`).
- Modifications : la variante courante départage des variantes également strictes (variable :
  `MakeTyped` ; chemin : `SetIn` ; `lset` : `AnnotListSetElement`, via `TclTypeSumCurrent`). Un indice
  `-2 - v` passé à la validation code cette préférence.
- `type cast S {v}x` : l'étiquette sous le type d'une somme nomme la variante (`TclAnnotSettle`).
  Avant : ignorée (`type cast B {s}5` donnait `B.i`).
- Test `t66_variantes_meme_forme`. Les autres tests et les exemples sont inchangés.

### v15n — règles de conversion entre variantes (23 octobre 2026)

Sources de types : `tclTypes.c`, `tclTypes.h`, `tclTypePath.c`, `tclAnnotObj.c`. Pas de patch noyau.

- `type convert S/a S/b {{x} ...}` : une règle d'une variante vers une autre de la même somme (clé
  `S/a\1S.b` dans la table des conversions). Refus : sommes différentes, variante inconnue, même
  variante, variante mêlée à un type.
- `TclTypeVariantConvert` (`tclTypes.c`) : la règle ; sinon, variantes de même forme : erreur qui propose
  la règle ; sinon le cast ordinaire entre les types des variantes. Utilisée par la lecture d'une
  variante inactive (`$t(fahrenheit)`, `tclTypePath.c`, remplace le cast de v15k) et par le cast
  `{S/b}$v` (`TclAnnotSettle`), qui ignorait jusqu'ici la variante demandée (`{temp/fahrenheit}$t`
  restait `temp/celsius`).
- `type cast S/v valeur` : accepté (avant : `unknown type "v"`).
- Tranche la question ouverte de v15k : cast pour des variantes de formes différentes, règle ou refus
  pour des variantes de même forme.
- Test `t67_conversion_variantes`.

### v15o — fuite de `lset`, type perdu par `lpop` (23 octobre 2026)

Source de types : `tclAnnotObj.c`. Patch noyau : `lset-reference.patch` (tclCmdIL.c, tclExecute.c,
tclVar.c), à appliquer après `set-nom-substitue.patch` (dernier de `ORDRE.txt`).

- Cause : Tcl 9.0 n'a pas UNE convention pour la référence que rend un `setElementProc` de liste
  abstraite. `TclLsetList` (donc `lset L 0 9` compilé, et `lset L {0} 9`) et `lset` non compilé à
  plusieurs indices en ajoutent une : la valeur rendue doit être sans référence. `INST_LSET_FLAT`
  (`lset M 0 1 9` compilé) et `lpop L i` l'utilisent telle quelle : elle doit en avoir une. Notre
  `AnnotListSetElement` suivait la seconde, d'où une référence en trop sur chaque `lset` à un indice
  (~170 octets ; 17 Mo pour 100 000 `lset`). La liste abstraite de test de Tcl (`tclTestABSList.c`)
  suit la première : la changer aurait cassé `abstractlist.test`.
- Correction : une seule convention, celle de `TclLsetList` (sans référence). `AnnotListSetElement`
  la suit ; `INST_LSET_FLAT` (`tclExecute.c`) et `lpop` à indices (`tclCmdIL.c`) ajoutent la
  référence qu'ils supposaient.
- Trouvé en route : `lpop L` sans indice modifiait EN PLACE la valeur non partagée d'une liste typée ;
  la variable voyait alors une valeur sans type et perdait son contrat (`type get $L` vide). Une liste
  abstraite est maintenant copiée avant modification (`tclCmdIL.c`), comme pour `lset`.
- Et : une valeur confiée sans référence à `Tcl_ObjSetVar2` puis remplacée par sa version retypée
  n'était jamais libérée (`tclVar.c`, après `TclTypedVarPrepareWrite`) ; et en cas d'échec du
  contrat, le nettoyage visait la valeur intermédiaire au lieu de celle de l'appelant.
- Tests : `t68_lset_reference` (mesure la mémoire sous Linux). Suites Tcl `lset*`, `lpop`, `list*`,
  `cmdIL`, `abstractlist`, `lseq`, `set*`, `var`, `upvar`, `append*`, `incr*`, `trace` : 1903
  réussis / 84 sautés / 0 échec, comme la v15.

### v15p — forme compacte (prototype), `type c`, `tcl::unsupported::abi` (23 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypes.c`, `tclTypes.h`, `tclTypePath.c`, `tclTypedVar.c` ; nouveau
`typeparse/tclCompact.h` (pour les extensions, pas copié dans `generic/`). Patch noyau :
`tip759-memoire.patch` (tclCompExpr.c, tclParse.c), dernier de `ORDRE.txt`.

**`TclType` change de taille** (deux champs) : tout ce qui inclut `tclTypes.h` doit être recompilé. `maj.sh`
fait `make clean` ; à la main, faire de même.

- `tcl::unsupported::abi` : `byteOrder`, `pointer`, taille et alignement dans une structure de `i8 … i64 f32 f64
  ptr`, mesurés à la compilation (`offsetof` sur `struct {char c; T x;}`). `TclTypeAbiAlign`.
- Forme compacte (doc § 12.1) : `tcl::unsupported::compact ?on|off?`, `… info V`, `… layout T` ; variable
  d'environnement `TCL_TYPES_COMPACT=1`. Types d'objets `compactlist` (V d'une `list.T`) et `compactelem`
  (vue sur une case), enregistrés, ainsi que `annotated`. Branchements : `TclNewAnnotated` et
  `TclNewAnnotatedOwn` (création), `AnnotListIndex` (vue typée), `AnnotListGetElements` (liste gardée à côté
  des cases), `ValidateG` (cases valides par construction), `SetIn` (écriture), `ReadSteps` (lecture directe de
  `$P(i.x)`).
- `type c T …` (doc § 12.2, devenu `type {c!}export` en v15q) : en-tête C, `_Static_assert` compris. Vérifié avec gcc (C11) ; avec `-m32`, les
  assertions d'un `{int(s,32); double}` échouent comme prévu (`double` aligné sur 4).
- Exemple géométrie : `geo_types.h` est produit par `tclsh geo_types.tcl > geo_types.h` ; `geo.c` l'inclut et lit
  les points d'une forme compacte en place (aire de 10 000 points, voie objet : 564 → 29 µs).
- Tests : `t69_abi`, `t70_compact` (chaque cas dans les deux formes : identiques), `t71_type_c`. Tous les tests et
  exemples donnent la même sortie avec `TCL_TYPES_COMPACT=1` et sans.

**Bugs trouvés en route** (valgrind sur un tclsh construit avec `-DPURIFY`, où les `Tcl_Obj` passent par
`malloc` ; la plupart existaient en v15) :

- `$P(0.x)` après `set e [lindex $P 0]` : plantage ; `set P(0.x) 7.5` remplaçait alors tout le point par `7.5`.
  `lindex` enveloppe l'élément dans V, et le chemin posait une annotation sur cet objet annoté (un A dans un A,
  lu comme un seul élément). `WrapSlotHint` annote maintenant le contenu (`tclTypePath.c`).
- Message « fits variants … equally » (v15m) : la liste qui citait la valeur la libérait quand elle n'avait pas de
  référence (`tclTypes.c`, `tclTypedVar.c`).
- `x is T = v` et `set {T}x …` refusés : le drapeau du contrat était remis sur une variable déjà détruite
  (`TclTypedVarDeclare`, `TclSetAnnotatedCmd` : la variable est relue).
- `type binary decode`, voie C : fuite des champs déjà lus quand le codec passe la main à la couche Tcl
  (`BinFastDec`).
- `SetIn` : le contenu d'une partie écrite était libéré deux fois quand le conteneur ne le garde pas (forme
  compacte).
- Code TIP 759 (`tip759-memoire.patch`) : `ParseExpr` lisait `nestedPtr->term` après `TclStackFree(nestedPtr)`
  (corps `expr` de procédure) ; `TclSubstTokens` gardait la référence rendue par `Tcl_ExprObj` pour un mot `(…)`
  (fuite à chaque évaluation).

Restent (déjà en v15, hors types) : à la sortie par `exit` en plein script, quelques objets de la ligne en cours
ne sont pas libérés (`executable_pe.tcl`), sans conséquence.

### v15q — `type def {-compact}T`, `type is {compact?}`, `type {c!}export` (23 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypes.c`, `tclTypes.h`. Patch noyau : `compact-conversions.patch`
(tclStringObj.c, tclBinary.c), dernier de `ORDRE.txt`. `TclType` grandit encore d'un champ : `make clean`.

- `type def {-compact}T DÉF` : option (annotation locale) sur le NOM du type ; marque `compactWanted` dans le
  descripteur. Refus : type qui n'est pas une liste d'éléments à disposition (la définition est annulée, le nom
  reste libre), option inconnue, alias, famille.
- Les valeurs d'un tel type sont toujours en cases : `TclCompactFrom` normalise au lieu de refuser (`norm` dans le
  tampon, gardé par les copies et les écritures) et ne garde pas la chaîne d'origine.
- Conversions sur une copie : `TCL_ANNOT_CONV` (tclTypes.h) donne, pour un contenu compact, une copie en chaîne
  gardée à côté des cases (`TclCompactConv`) ; utilisé par `Tcl_GetCharLength`, `Tcl_GetUniChar`,
  `Tcl_GetUnicodeFromObj`, `Tcl_GetRange`, `TclStringReverse`, `Tcl_GetBytesFromObj` (patch) et par
  `TclAnnotUnwrap` pour toute demande autre que liste (dict, nombres…). `TclStringReverse` ne retourne plus en
  place le contenu d'une valeur annotée. `tcl::unsupported::content` rend une copie qui partage les cases.
  Pour l'interrupteur global aussi : `string length $P` ne défait plus la forme compacte.
- `type is {compact?}X` : X valeur en cases → 1 ; sinon, nom de type → la marque ; sinon 0. Questions inconnues
  refusées.
- `type {c!}export T …` remplace `type c` ; `{llvm!}export` : « not available yet » ; sans cible ou cible
  inconnue : refus.
- Tests : `t72_compact_type` ; `t71_type_c` passe par `{c!}export` ; `t70_compact.out` : `string length` garde
  désormais la forme compacte. `geo_types.tcl` emploie `{c!}export`.

### v15r — `geo.c` écrit avec les fonctions de stub prévues (24 octobre 2026)

Pas de changement du noyau ni des sources de types.

- `typeparse/tclAnnotatedApi.h` (pour les extensions) : `Tcl_AnnotatedGetType`, `Tcl_AnnotatedCreate`,
  `Tcl_AnnotatedGetParts` (noms et conventions du planning) et `Tcl_AnnotatedGetCells` (proposée : les cases
  d'une liste compacte, en lecture seule), écrites en fonctions `static inline` sur l'API publique (`type get`,
  `type cast`, `::tcl::unsupported::content`, `tclCompact.h`). Gardées par `#if !defined(TCL_ANNOTATED_STUBS)
  && !defined(Tcl_AnnotatedGetType)` : les vraies fonctions de stub, macros de `tclDecls.h`, les remplaceront
  sans conflit de noms.
- Limites de la cale : elle passe par l'interpréteur ; `Tcl_AnnotatedGetParts` recopie le contenu (tableau
  valable jusqu'au 8e appel suivant du thread, libéré à la fin du thread) au lieu de lire en place.
- `geo.c` : la voie objet n'emploie plus que ces fonctions (types en `Tcl_Obj *` créés une fois, données du
  client des commandes `_obj`). Mêmes résultats (`verifier.tcl`, deux formes), mêmes vitesses ; valgrind propre.

### v15s — procédures typées plus rapides (24 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypes.c`, `tclTypes.h`, `tclTypesInt.h`, `tclTypeGeneric.c`,
`tclTypePath.c`, `tclTypedVar.c`. Patch noyau : `procedures-typees.patch` (tclCompExpr.c, tclExecute.c),
dernier de `ORDRE.txt`. `TypeData` change : `make clean`.

Profil (callgrind) de `geo::perimetre` : chaque `X is T = $x` coûtait 3,3 µs, dont un tiers à réanalyser le
texte du type (`TclCompileType`) à chaque appel, et le reste à empiler puis dépiler une note.

- Classement d'une annotation gardé dans l'objet texte (`ClassifyAnnot`, type d'objet `annotclass`) : valable
  pour la même table de types (interp, `uid`) à la même génération (`gen`, augmentée par tout `type def`, toute
  famille, toute annulation).
- `::tcl::unsupported::declare` (`X is T = v`) : valeur déjà de type T sans note → rangée telle quelle ; valeur
  sans annotation → construite directement (`TclTypeComplete` + `TclNewAnnotated`), sans note ni dépilage.
  `TclTypedVarDeclare` : une seule recherche de la variable (`TclPtrSetVar`).
- `tclCompExpr.c` : dans une procédure, le nom affecté par `x = …` ou `x is T = …` devient une variable locale
  compilée (plus de table de hachage créée puis détruite à chaque appel).
- Lecture `$a(x)` compilée : le résultat passe par la pile sans passer par le résultat de l'interpréteur
  (`TclTypedVarGetElementVar`, `tclExecute.c`).
- Mesures (µs) : `X is point = $a` 3,30 → 0,58 ; `V is vecteur = (1.0, 2.0)` 3,78 → 0,70 ;
  `geo::distance` 14,6 → 4,7 (Tcl nu : 1,9). Géométrie, N = 10 000 : périmètre 163 → 46 à 52 ms (Tcl nu 17 à 19) ;
  Bézier 99 → 53 ms ; aire 15 → 11 à 13 ms. `dedans_tous` ne bouge pas (≈ 255 ms contre 65) : ce sont les
  lectures `$a(y)` (≈ 0,2 µs chacune contre 0,06 pour `lindex`), prochaine cible.
- **Trouvé en route** (existait depuis v15g) : l'élément d'une `list.T` lue par chemin (`lindex $t(children) 0`,
  `foreach c $t(children)` dans une procédure) sortait sans type quand le contenu était partagé : le typage de
  l'élément dépendait du partage de l'objet. `AnnotListIndex` type maintenant l'élément dans tous les cas (objet
  neuf si V est partagé). `arbre_graphe.tcl` en dépendait.
- Test `t73_procedures_typees` (mêmes sorties que la v15).
- Sorties attendues corrigées après un passage de `maj.sh` sous MinGW64 (24 octobre) :
  `t28_type_deref.tcl.out` (liste des sous-commandes de `type`, `export` et `is` depuis la v15q) et
  `t24_produit_champ` (message de la v15l ; doublon `.tcl.out` retiré). Ces sorties nommées
  `*.tcl.out` échappaient à mes vérifications. `t68_lset_reference` n'écrit plus rien quand il n'y a
  pas de fuite : sous Windows (sans `/proc`), la mesure n'est pas faite et la sortie est la même.

### v15t — `{-compact}` sur un produit, listes en cases dans les champs (24 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypes.c`, `tclTypes.h` (un champ de plus dans `TclType` : `make clean`).
Pas de patch noyau.

Essai de Florent : `type def {-compact}pointC {{f64le}x; {f64le}y}` dans `geo_c.tcl` était refusé, la forme
compacte n'étant prévue que pour une liste.

- `type def {-compact}P` sur un produit qui a une disposition : toute liste de P est en cases, nombres
  normalisés (comme `type def {-compact}L list.P`). `type is {compact?}P` vaut 1. Un produit avec un champ
  `string` reste refusé, avec un message qui cite maintenant les deux cas.
- Une liste champ d'un produit (`{list($n).pointC}pts` dans `polyC`), y compris dans un produit imbriqué, est
  mise en cases dans les mêmes cas qu'une liste seule (type ou élément `{-compact}`, ou forme compacte
  activée partout). Fait à la création de la valeur annotée (`TclNewAnnotated`, `TclNewAnnotatedOwn`), donc
  aussi après une écriture par chemin, `lappend p(pts)`, `type binary decode`. `TclType.compactFields` garde
  si un produit a de tels champs, pour ne rien parcourir sinon.
- Mêmes octets par `type binary encode` (codec C et codec Tcl) que sans cases.
- Mesure : avec `{-compact}pointC`, la voie octets de `geo_c.tcl` est plus lente (aire : encodage 1,1 → 4,5 ms) :
  normalisation à la construction de `polyC`, puis lecture case par case par l'encodeur. Encoder directement
  depuis les cases est noté au planning ; `geo_c.tcl` reste sans `{-compact}`.
- Correction de ma réponse du 24 octobre : un champ `{ptsC}pts` avec `ptsC` = `list.pointC` n'a pas de forme
  binaire parce qu'une liste sans compte n'en a pas (choix assumé), pas à cause du nom.
- Tests : `t72_compact_type` (un produit est accepté), nouveau `t74_produit_compact`.
- `exemples/geometrie/bench.tcl` prend le Tcl nu pour référence : `(/ 2.7)` = 2,7 fois plus lent, `(x 13.0)` =
  13 fois plus rapide.

### v15u — boucles sur une liste typée (24 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypedVar.c`, `tclTypes.h` (deux fonctions déclarées, pas de
changement de structure). Patch noyau : `boucles-typees.patch` (`tclExecute.c`, `tclCmdAH.c`), dernier de
`ORDRE.txt`.

Profil d'un `foreach q $P {}` sur un `polygone` de 10 000 points : 18 fois le Tcl nu. `foreach` et `lmap`
copient la liste qu'ils parcourent ; pour une liste annotée, la copie de A duplique V, chaque élément y était
typé (une nouvelle valeur annotée), puis jeté avec la copie. Et chaque tour passait par les procédures de liste
abstraite (longueur, élément), chacune résolvant à nouveau l'annotation, puis par l'écriture complète de la
variable (`TclPtrSetVarIdx`).

- `TclAnnotIterList(A)` : pour une liste typée dont les éléments ont un type, rend V une fois tous ses éléments
  typés dans V (typés sur place si V n'est pas partagé ; gardés tant que la valeur vit). `foreach` / `lmap`,
  compilés (`INST_FOREACH_START`) ou non (`EachloopCmd`), parcourent alors V comme une liste ordinaire : la
  variable reçoit l'élément typé. Sinon (forme compacte, liste nue `{list}`, élément qui ne se type pas), rien ne
  change : la boucle passe par A.
- Variable de boucle sans contrat qui reçoit une valeur typée sans note : écriture directe (comme une valeur
  ordinaire), bit `VAR_TYPED` posé ; l'ancienne valeur n'est plus d'abord remplacée par son contenu.
  `TclTypedVarPrepareWrite` sort tout de suite dans le même cas (`TclAnnotIsSettled`).
- `TclAnnotInfo` : cas courant (référence de type, sans note) lu directement ; `AnnotListLength` et
  `AnnotListIndex` : chemin direct pour une liste typée dont l'élément est déjà typé dans V.
- Essayé puis retiré : typer les éléments dans l'original à chaque copie de A. Bézier (voie C objet) y perdait :
  sa liste résultat est copiée sans jamais être parcourue, 10 000 éléments typés pour rien.
- Mesures (µs, 10 000 points) : `foreach q $P {}` 2 623 → 238 (Tcl nu 164) ; `lmap q $P {lindex $q 0}` 3 124 → 771
  (Tcl nu 427) ; `lmap q $P {lindex $q(x)}` 5 120 → 1 480. Géométrie, écart avec le Tcl nu : aire / 3.4 → / 2.2,
  périmètre / 2.7 → / 1.9, englobant / 6.7 → / 3.7, dedans_tous / 3.6 → / 2.6, Bézier / 2.7 → / 2.4.
  Ce qui reste dans les boucles est surtout la lecture `$q(x)` (point suivant du planning).
- Test `t75_boucles_typees` : mêmes sorties qu'avant le changement (boucle compilée ou non, plusieurs
  variables ou listes, variable sous contrat, liste modifiée pendant la boucle, somme, liste nue, liste vide).
- `exemples/geometrie/bench.tcl` écrit ses résultats en tableaux markdown.

### v15v — lecture `$a(champ)` et nombres typés dans `expr` (24 octobre 2026)

Sources de types : `tclTypePath.c`, `tclAnnotObj.c`, `tclTypes.h` (une fonction déclarée). Patch noyau :
`expr-nombres-types.patch` (`tclExecute.c`), dernier de `ORDRE.txt`.

Profil de `foreach a $P {set s [expr {$s + $a(x)}]}` : une lecture `$a(x)` coûtait ≈ 730 instructions (recherche
du champ par son nom, règles générales du chemin), puis l'addition ≈ 1 000 de plus : l'opérande typé faisait
quitter à l'exécuteur son chemin rapide (`GetNumberFromObj`), et chaque conversion repassait par
`TclAnnotUnwrap`.

- Cache du champ à l'endroit de la lecture : l'objet index d'une lecture compilée (`x` dans `$a(x)`, littéral du
  bytecode) garde le type produit vu la dernière fois et l'indice du champ (type d'objet `pathfield`). Même type :
  l'élément est lu directement. Les descripteurs de types ne changent jamais (une redéfinition est refusée) ; le
  nom du champ est revérifié. Seulement pour un nom simple et un champ « simple » : une somme (et son sélecteur
  `S($f)`), un lien `var`, `list.any`, un lien de frontière gardent le chemin général.
- `TclAnnotNumericContent` : une valeur typée `int` ou `double` (genre, nominal, famille, `int(s,n)`) sans note,
  dont le contenu est déjà un nombre. L'exécuteur lit ce contenu directement (`GetNumberFromObj`, et la conversion
  en `double` de `ExecuteExtendedBinaryMathOp`), comme le faisait `TclAnnotUnwrap`. Le résultat se construit
  comme avant : jamais dans le contenu de l'opérande (une variable `{double}d` reste intacte).
- Mesures : lecture `$a(x)` dans `expr` ≈ 0,52 → 0,14 µs (Tcl nu, `lindex` : 0,05) ;
  `foreach a $P {set s [expr {$s + $a(x)}]}` sur 10 000 points 5,2 → 1,5 ms (Tcl nu 0,64). Géométrie, écart avec le
  Tcl nu : aire / 2.2 → / 1.8, périmètre / 1.9 → / 2.1 (bruit de mesure ; ce calcul passe surtout par des appels de
  procédure), englobant / 3.7 → / 3.0, dedans_tous / 2.6 → / 2.1, Bézier / 2.4.
- Ce qui reste par lecture : la valeur typée du champ (un objet alloué puis libéré, ≈ 140 + 300 instructions). La
  supprimer demanderait que `expr` sache, à la compilation, qu'il ne veut qu'un nombre.
- Test `t76_lecture_champ` : mêmes sorties qu'avant (champ de même nom à une autre place dans un autre produit,
  somme, lien `var`, `list.any`, opérandes typés intacts, champ inconnu).

### v15w — `type binary encode` / `decode` depuis et vers les cases (24 octobre 2026)

Sources de types : `tclTypes.c`, `tclAnnotObj.c`, `tclTypes.h` (trois fonctions déclarées). Pas de patch noyau.

Avec `type def {-compact}pointC`, la voie octets de `geo_c.tcl` devenait plus lente (v15t) : l'encodeur relisait
chaque case par une vue.

- Encodage : une liste en cases dont l'élément a, sous les options de l'appel (`-align`, `-endian`), exactement
  la disposition de sa case (mêmes scalaires aux mêmes décalages, même taille, boutisme de la machine) est écrite
  par copie de ses scalaires : un seul `memcpy` quand la case n'a pas de remplissage, une copie par scalaire sinon
  (le remplissage reste à zéro). Sinon, chemin ordinaire.
- Décodage : une liste qui serait de toute façon en cases (type ou élément `{-compact}`, ou forme compacte
  partout) est lue directement dans un tampon de cases (`TclCompactNew`), sans objet par élément. Pas avec
  `-strictpad` (qui vérifie le remplissage : chemin ordinaire).
- Fonctions : `TclCompactFlat` (scalaires d'une case, à plat), `TclCompactData` (les cases d'une liste
  compacte), `TclCompactNew` (liste compacte neuve) ; côté codec, `BinFlat` et `BinCellsMatch` comparent la
  disposition binaire à celle des cases.
- Mesures (`polyC` de 10 000 points, `-align natural`) : encodage 474 → 15 µs, décodage 3 056 → 10 µs. Dans
  `geo_c.tcl` avec `{-compact}pointC`, l'encodage de l'aire (voie octets, `geo::octets`) passe de 4,5 ms (v15t) à
  ≈ 1,0 ms ; le reste est la construction de `polyC` depuis le polygone (`content` 0,25 ms, normalisation 0,59 ms).
  `geo_c.tcl` reste sans `{-compact}` ; la suite serait un cast de `list.point` vers `list.pointC` sur les cases
  mêmes (disposition identique), sans passer par le texte.
- Test `t77_binaire_cases` : mêmes octets que le codec Tcl et que sans cases (`natural`, `packed`, `4`), relecture,
  autre boutisme, `-strictpad`, compte faux, liste vide.

### v15x — cast vers une liste en cases, `Tcl_AnnotatedCreateCells` (24 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypes.c`, `tclTypes.h`, `tclAnnotatedApi.h`. Exemple : `geometrie/geo.c`,
`geometrie/geo_c.tcl`. Pas de patch noyau.

- Cast vers une liste dont les éléments ont une disposition en cases, quand le résultat serait en cases
  (`TclCompactCast`, appelé par `TclTypeCast` pour un cast liste → liste) : depuis une liste en cases de même
  disposition (`list.point` → `list.pointC` : mêmes scalaires, mêmes tailles, même signe), copie d'un bloc ;
  depuis une liste ordinaire, les éléments sont écrits directement dans les cases. Sinon (signe différent,
  texte invalide, compte faux), le cast ordinaire, avec ses messages. Les règles `type convert` entre éléments ne
  s'appliquaient déjà pas à un cast liste → liste. Mesure, 10 000 points : `type cast list.pointC $P` 990 → 237 µs
  (polygone ordinaire), 2 990 → 12 µs (polygone en cases).
- `tcl::unsupported::compact cells TYPE OCTETS ?STRIDE?` : une valeur du type liste TYPE dont les cases sont les
  octets donnés ; seuls les scalaires sont copiés (le remplissage reste à zéro) ; contrôle du stride, de la longueur
  et du compte `list(N)`. Toujours en cases.
- `Tcl_AnnotatedCreateCells(interp, type, data, n, stride, &res)` (`tclAnnotatedApi.h`) : une valeur depuis un
  tableau C, par la commande ci-dessus en attendant une vraie fonction de stub.
- `geo.c` : `bezier_echantillons` remplit un tableau de `Point` et le donne à `Tcl_AnnotatedCreateCells` :
  2,3 ms → 0,27 ms pour 10 000 points (x 9 → x 77 sur le Tcl nu). `geo_c.tcl` : `type def {-compact}pointC`, et
  `geo::octets` passe par `type cast list.pointC $v` au lieu du contenu : voie octets de l'aire 1,28 → 0,56 ms
  (x 2.9 → x 7.7), périmètre x 12.6 → x 37.1.
- Test `t78_cases_cast_c` : casts (mêmes résultats qu'en v15w), `compact cells` et ses erreurs.

### v15y — Tcl annoté : boucles en cases, champs typés sur place, déclarations, données de l'interpréteur (25 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypes.c`, `tclTypes.h`, `tclTypePath.c`, `tclTypedVar.c`, `tclVarRef.c`.
Patch noyau : `donnees-interp.patch` (`tclInt.h`, `tclBasic.c`), dernier de `ORDRE.txt`. **La structure `Interp`
change** : tout doit être recompilé (`maj.sh` fait `make clean`), extensions comprises si elles incluent `tclInt.h`.

- Boucle sur une liste en cases (forme compacte) : `foreach` / `lmap` parcourent la liste des éléments gardée à
  côté des cases, typée une fois pour toutes, comme une liste ordinaire depuis la v15u. Forme compacte partout,
  10 000 points : `foreach q $P {}` 1,8 → 0,18 ms ; `foreach … {expr {$s + $q(x)}}` 3,5 → 1,1 ms.
- Champ d'un produit typé sur place à sa première lecture `$a(x)` (comme les éléments d'une liste typée) : la
  lecture suivante rend la valeur typée gardée, sans rien allouer. Seulement dans un contenu privé (non partagé,
  liste ordinaire) : une liste partagée avec du Tcl non typé ne change pas (test `t79`). Boucle
  `foreach q $P {set s [expr {$s + $q(x)}]}` : 1,5 → 1,1 ms (Tcl nu 0,6).
- `X is T = v` : écriture directe (contrat posé) quand la variable est locale, sans trace, et la valeur typée sans
  note ; sinon `TclPtrSetVar` comme avant (trace, `upvar`, tableau).
- `donnees-interp.patch` : trois pointeurs dans `Interp` (`typesData`, `typeRefsData`, `varRefData`) pour les
  données du système de types, toujours enregistrées aussi comme `assocData` ; chaque accès évite une recherche
  `Tcl_GetAssocData` (≈ 200 instructions), y compris à la fin de chaque appel de procédure
  (`TclVarRefFrameGone`).
- Mesure, `geo::distance` (4 procédures, 5 déclarations) : 37 400 → 34 400 instructions par appel (Tcl nu
  ≈ 20 000). Le bench géométrie ne bouge pas au-delà du bruit (les données y sont partagées avec les listes
  d'origine, et sans forme compacte) : étape annotée / 1.9 à / 3.0 du Tcl nu.
- Mémo des textes de types déjà analysés (`TclTypeParse`, table `parsed` de `TypeData`, vidée quand les noms
  changent, bornée à 4 096 entrées) : `set {point}p 1.0 2.0` recompilait le texte `point` à chaque exécution (le texte
  d'une annotation est recopié à chaque fois, le cache des objets ne le retrouvait pas). 17 300 → 12 400
  instructions par `set {point}p 1.0 2.0` dans une boucle. `TypeData` change : `make clean`.
- Libération des valeurs annotées (point du planning « un drapeau pour éviter la recherche `SelfCell` ») : la
  recherche n'a lieu que si une case `SelfCell` existe (drapeau global depuis la v15g) ; mesurée alors à ≈ 120
  instructions par valeur libérée, 1,4 % d'une boucle de constructions.
- Ce qui reste dans un appel typé : l'appel de `::tcl::unsupported::declare` comme une commande (≈ 600
  instructions par déclaration) ; le compiler en une instruction demanderait une nouvelle instruction du bytecode.
- Test `t79_lectures_declarations` : mêmes sorties qu'en v15x.

### v15z — `lappend` sous contrat en temps linéaire (25 octobre 2026)

Source de types : `tclTypedVar.c`. Pas de patch noyau.

Sous contrat, `lappend` copiait tout le contenu de la liste, y ajoutait l'élément, puis revalidait tout le résultat :
un temps quadratique (20 000 points : 7,7 s pour une `list.point`, 0,19 s en forme compacte, 7,7 ms en Tcl nu).

- Quand la variable est seule à tenir sa valeur (et la valeur seule à tenir son contenu), cas de la boucle
  `lappend L …`, l'élément est validé seul (`TclTypeComplete` sur une copie), puis ajouté au contenu même. Les
  éléments déjà là sont valides par le contrat. En cas de refus, rien n'a changé et le chemin ordinaire refait le
  travail, avec ses messages : la variable reste intacte, comme avant.
- Seulement pour une liste extensible (`list.T`, pas `list(N)`) dont l'élément est « simple » (`PlainElemType` :
  scalaires, produits, listes et dicts de tels types) : une somme (variante à garder), un lien `var` (nom canonique
  à construire), `list.any`, un lien binaire passent par le chemin ordinaire.
- Une valeur partagée (copiée dans une autre variable, parcourue par un `foreach` en cours) passe par le chemin
  ordinaire : la copie ne change pas.
- Mesure, 20 000 `lappend L [list $i.5 1.5]` dans une procédure : `list.point` 7,7 s → 12 à 18 ms, forme compacte
  0,19 s → 11 à 18 ms, Tcl nu 8 à 12 ms (machine chargée : rapport ≈ 1,4).
- L'élément ajouté est tenu par une référence pendant l'ajout : une liste en cases le recopie dans ses cases
  sans le garder (valgrind l'a signalé comme fuite dans une première version).
- Test `t80_lappend_contrat` : mêmes sorties qu'en v15y. **Relevé en l'écrivant** (déjà en v15y, pas corrigé ici) :
  `lappend S {nom}carré` dans une `list.forme` (somme `{{double}cote, {string}nom}`) range l'élément sans variante
  (`type get` rend une chaîne vide au lieu de `forme.nom`).

### v16a — codec C : chaînes, sommes de littéraux, sommes balisées (25 octobre 2026)

Source de types : `tclTypes.c`. Pas de patch noyau.

- Chaînes de taille fixe (`string(raw,N)` : octets ; `string(ENC,N)` : texte, complété de zéros à l'écriture,
  zéros de fin retirés à la lecture) et terminées par un zéro (`string(ENC,z)`, zéro de deux octets en utf-16 et
  ucs-2), comme la couche Tcl ; profil d'encodage strict (une erreur rend la main à la couche Tcl et à ses messages).
- Sommes de littéraux de même longueur (`{"MZ"}`, `{"PE\0\0"}`) : un des littéraux octet pour octet, sinon la
  couche Tcl.
- Sommes balisées `S($champ)` et `S(=texte)` : la balise (champ déjà lu ou écrit du produit englobant) choisit la
  variante, comparée comme `tagEq` (entiers par valeur, sinon texte) ; à l'écriture, la variante de la valeur doit
  être celle de la balise. La valeur lue garde sa variante, même comme champ.
- Alignement 1 pour ces formes, comme `alignOf` de la couche Tcl.
- Tailles lues ailleurs ou calculées (`string(raw,$len)`, préfixes), `at(...)`, liens `*(...)` : toujours la couche Tcl.
- Mesures (petit en-tête de 34 octets : signature, chaînes fixes et à zéro final ; bloc à somme balisée) :
  encodage 41 → 1,0 µs, décodage 57 → 1,3 µs ; bloc balisé 66 → 1,2 µs.
- **Trouvé en mesurant** (depuis le codec C de décodage) : `type binary decode` convertissait les données en
  tableau d'octets AVANT de savoir si le codec C couvrait le type. Pour un type qu'il ne couvre pas, la couche Tcl
  les reconvertissait en chaîne (`string first` d'un `cstring`) : tout le fichier changeait de représentation
  dans les deux sens à chaque appel. Le type est maintenant examiné d'abord. `exemples/niveau2.tcl` (lecture de
  `tclsh` lui-même) : 1,8 s → 0,1 s.
- Test `t81_codec_c_chaines` : mêmes octets et mêmes valeurs (texte, type, variante) que la couche Tcl, en
  `natural` et par défaut ; balise inconnue, littéral faux, données tronquées (messages de la couche Tcl). Tous les
  exemples donnent la même sortie avec le codec C et avec `set ::tcl_typebinaryc 0`.

### v16b — numéro de version lisible (25 octobre 2026)

Sources de types : `tclTypes.h`, `tclTypes.c`. Pas de patch noyau.

- `TCL_TYPES_VERSION` (`tclTypes.h`) et `tcl::unsupported::typesversion` : le tclsh dit quelle version il contient
  (`v16b`). À changer à chaque livraison, avec `typeparse/VERSION`.
- `typeparse/VERSION` : la version de l'archive, en clair.
- `maj.sh` affiche au début la version de l'archive et celle du tclsh installé, et vérifie après compilation et
  installation que le tclsh installé dit bien la version de l'archive (sinon : « ATTENTION … ») ; la ligne des
  tests rappelle la version testée.
- `typeparse/version.tcl` : pour un tclsh d'avant la v16b, devine la version à ce que chaque livraison a ajouté :
  codec C des chaînes (v16a), `lappend` linéaire (v15z), `compact cells` (v15x ; v15x et v15y ne se distinguent
  pas de l'extérieur), sinon « v15w ou antérieure ».

### v16c — déclarations et lectures de champ compilées (25 octobre 2026)

Sources de types : `tclTypes.c`, `tclTypes.h`, `tclTypedVar.c`, `tclTypePath.c`, `tclAnnotObj.c`.
Patch noyau : **`expr-declaration-champs.patch`** (`tclCompile.h`, `tclCompile.c`, `tclCompExpr.c`,
`tclExecute.c`), en fin de `ORDRE.txt`. Deux instructions nouvelles : la recompilation est complète.

- **`X is T = v` compilé** (instruction `declareLocal`, X variable locale d'une procédure) : plus d'appel de
  `::tcl::unsupported::declare`, plus de recherche de X par son nom. La commande reste pour les autres cas
  (hors procédure, nom qualifié `{::G}`, élément de tableau), avec les mêmes valeurs, contrats et messages.
  `TclTypedVarDeclareVar` (la variable déjà trouvée) ; `DeclareTyped` commun à la commande et à l'instruction.
- **Moins de copies dans la déclaration** : la liste neuve de `(a, b)`, que seule la pile tient, devient le
  contenu sans copie (une valeur partagée, `$L`, est copiée comme avant) ; plus de seconde copie dans
  `TclNewAnnotated` (`TclNewAnnotatedOwn`) ; un `int` ou un `double` partage son contenu, comme la lecture
  d'un champ (une valeur est immuable).
- **`$a(x)` lu comme nombre dans `expr`** (instruction `loadFieldNum`) : opérande d'un opérateur
  arithmétique (`+ - * / % **`, unaires `-` `+`) ou d'une comparaison numérique (`< > <= >= == !=`), dans une
  procédure. Si `a` est un produit typé sans trace de lecture et `x` un champ `int` ou `double`, la valeur
  poussée est le nombre du contenu, sans l'enveloppe du type (l'opérateur n'en lisait que le contenu) ; dans
  une vue sur une case (forme compacte), il est lu directement dans la case (`TclCompactFieldNumber`). Sinon
  l'instruction fait exactement `loadArray` (tableau ordinaire, erreurs, `eq`/`ne` non concernés). Le
  compilateur réécrit `push "x"; loadArray %a` produit pour l'opérande (`NumericFieldLoad`).
- **`nom = v` dans une procédure** : `storeScalar` sur la variable locale, au lieu de `storeStk` (recherche
  par le nom à chaque affectation). Traces, liens `upvar`, contrats : le chemin ordinaire de `storeScalar`.
- **`lindex` sur une liste en cases** : la vue typée sans repasser par la résolution du type de la liste.
- Mesures (ns par opération, boucle déduite, Linux) :

| opération | v16b | v16c |
|---|---:|---:|
| `A = $x` | 50 | 28 |
| `A is double = $x` | 313 | 83 |
| `A is point = $p` | 147 | 33 |
| `A is point = (1.0, 2.0)` | 357 | 196 |
| `$p(x) * 2` | 91 | 59 |
| `$c(x) * 2`, `c` vue sur une case | 113 | 64 |
| `lindex $C 0`, liste en cases | 239 | 177 |

- `geo::aire` (étape 2, 10 000 points ; instructions comptées par callgrind) : forme ordinaire 63,5 → 51,6
  millions, forme compacte 114 → 76 millions. La forme compacte reste plus lente (1,5 fois) : chaque `lindex`
  fabrique une vue (deux objets, créés puis libérés).
- Tests `t82_declaration_compilee` (valeurs, contrats, messages, liens, traces, forme compacte, somme ; repli
  par la commande pour un nom qualifié et hors procédure) et `t83_lecture_champ_affectation` (mêmes
  résultats et mêmes erreurs que `loadArray` : tableau ordinaire, variable non tableau, champ produit ou
  chaîne, champ inconnu, lien ; affectations : traces d'écriture, contrat, lien, global).
- Essayé et retiré : sauter, dans `TclFreeObj`, la recherche des lignes de continuation (TIP 280) quand la
  table est vide ; elle ne l'est jamais (les scripts sourcés y laissent leurs entrées).

### v16d — codec C : tailles calculées, préfixes, at(...), liens (25 octobre 2026)

Sources de types : `tclTypes.c`, `tclTypes.h` (champ `binAtBody` : le type T de `at(EXPR).T`). Pas de patch
noyau ; la structure `TclType` change : recompilation complète.

- **Tailles et nombres dynamiques** : préfixe de longueur (`string(utf-8,int(u,16,be))`,
  `string(raw,int(u,8))`, `list(int(u,8)).T` ; préfixe tronqué comme `binary format` s'il déborde) et
  expressions sur les champs déjà lus ou écrits du produit : `$champ`, entiers, `+ - * / %` (division et reste
  au plancher, comme `expr`), moins unaire, parenthèses. `$h(off)`, `${x}`, `**`, un champ d'un produit
  extérieur, une taille négative : la couche Tcl. Après un préfixe qui désaligne la liste, ses éléments sont
  écrits et lus un par un (comme la couche Tcl) au lieu d'une copie des cases.
- **at(EXPR).T** : lu à la position EXPR (depuis le début de la valeur lue), le curseur ne bouge pas ; écrit à
  part (remplissage compté depuis le début de la partie) puis posé à la fin, dans l'ordre, des zéros jusqu'à
  la position si la sortie est plus courte. Les liens d'une partie sont écrits dans la partie.
- **Liens *(ORIGINE,REPR).T** : origines `//`, `.`, `./`, `../`, `../../` (débuts des structures englobantes
  suivis comme la couche Tcl) ; dans un produit, l'adresse est lue à sa place et la cible APRÈS tous les champs
  (ses tailles peuvent citer un champ qui suit) ; à l'écriture, l'adresse 0 puis les cibles après la valeur
  (alignées), adresse reportée ; une cible peut en ajouter d'autres. `opt(T)` : `none` = valeur nulle, `some`
  = la cible ; comme champ, le contenu nu (ce que garde le constructeur de la couche Tcl). Liste chaînée :
  jusqu'à 512 liens en cours, puis la couche Tcl ; un cycle : la couche Tcl (son message). Restent à la couche
  Tcl : référentiels nommés, `-linkdepth` fini, liens de frontière, `-dedupe`, lien nul d'un champ à défaut.
- Trouvé en route : une liste de liens en forme compacte (`list($n).*(//,u8).rec`) était copiée case par case
  comme des `rec` (le lien ignoré) ; `BinFlat` refuse maintenant les liens et `at(...)`.
- Mesures (µs, codec C / couche Tcl) : en-tête Pascal (préfixes) 1,3 / 36 à l'écriture, 1,7 / 54 à la
  lecture ; `string(raw,$len)` 0,9 / 51 et 1,1 / 68 ; `list(($a + $b) * 2).pt` 2,3 / 62 et 2,0 / 100 ;
  `at($off).list($n).pt` 1,9 / 107 et 3,0 / 163 ; deux liens `./` 1,6 / 121 et 1,6 / 108 ; liste chaînée de
  400 nœuds (`opt`) 0,10 / 304 ms à l'écriture, 0,23 / 1 444 ms à la lecture (la couche Tcl est quadratique).
- Tests `t84_codec_c_tailles`, `t85_codec_c_at`, `t86_codec_c_liens` : mêmes octets et mêmes valeurs (texte et
  type) que la couche Tcl, `-align natural`, `-offset`, `-consumed`, erreurs et cas non couverts par la couche
  Tcl. Tous les exemples donnent la même sortie avec le codec C et avec `set ::tcl_typebinaryc 0`, dans les
  deux formes.
- **`maj.sh`, détection des patchs déjà appliqués** (corrigé après la livraison) : après la v16c,
  `index-chemins-noyau.patch` sortait en « CONFLIT » sur un arbre déjà à jour : `expr-declaration-champs.patch`
  ajoute ses lignes juste après les siennes et change ainsi son contexte, si bien que `patch -R --dry-run` ne le
  reconnaissait plus. Maintenant, sur une copie des fichiers touchés, `maj.sh` défait les m premiers patchs du
  dernier au premier (chacun retrouve alors exactement son contexte) ; le plus grand m qui se défait sans fuzz
  est le nombre de patchs déjà appliqués, les suivants sont appliqués. Vérifié sur la branche de base : arbre
  neuf (3 déjà là, 14 appliqués), relance (17 déjà appliqués), arbre sans le dernier patch (16 + 1) ; l'arbre
  obtenu est identique à celui de travail.
- **`maj.sh`, variable `TMP`** (corrigé après la livraison) : le dossier d'extraction s'appelait `TMP` ; sous
  MSYS2, `TMP` est exportée, et un `local TMP` l'est aussi : gcc, puis les tests qui font `file tempfile` (t32,
  t34, t35, t46), recevaient ce dossier, supprimé à la fin de l'étape 1 (« Cannot create temporary file »). Il
  s'appelle maintenant `XDIR`.

### v16e — affectation par tuple compilée (25 octobre 2026)

Sources de types : `tclTypes.c` (`TclTupleAssign` ; `DeepContent` ne refait plus une liste dont rien ne
change), `tclTypes.h`. Patch noyau : **`expr-tuple.patch`** (`tclCompile.h`, `tclCompile.c`, `tclCompExpr.c`,
`tclExecute.c`), en fin de `ORDRE.txt`. Une instruction nouvelle : recompilation complète.

- `(a, (b, c), d) = v` dans `expr` : une instruction `tupleAssign` au lieu de l'appel de
  `::tcl::unsupported::content` puis, pour chaque nom, `over`, `listIndexImm` (deux fois par niveau) et
  `storeStk`. Pile : noms, valeur, chemins → contenu. Les chemins sont un littéral établi à la compilation,
  une entrée `{LOCAL i0 i1 …}` par nom : `LOCAL` est la variable locale compilée du nom (écriture comme
  `storeScalar`), ou -1 (nom qualifié, hors procédure, côté gauche qui n'est pas fait que de noms : le nom est
  pris au même chemin dans la liste des noms, écriture comme `storeStk`). Mêmes règles qu'avant
  (`CollectTuplePaths` suit le parcours de l'ancien `EmitTupleStores`) : contenu profond d'un produit
  (règle B), élément absent = "", ordre des affectations, traces, liens, contrats, messages.
- `DeepContent` : une liste imbriquée sans annotation n'est plus refaite (elle l'était à chaque affectation).
- Mesures (ns par affectation, boucle déduite) : `(a, (b, c), d) = $v` 820 → 330 ; `(x, y) = $p` (point)
  340 → 170.
- Trouvé par valgrind : un élément absent à un niveau intermédiaire (`(a, (b, c)) = {1}`) laissait un objet vide
  perdu ; il donne maintenant "" tout de suite.
- Test `t87_tuple_bytecode` : imbrication, élément absent, littéral, produit, forme compacte, valeur de
  l'affectation, trace d'écriture, lien `upvar`, tableau (erreur), contrat (erreur), liste invalide, global.

### v16f — $P(*) rapide ; cstruct : voie objet par l'API prévue (25 octobre 2026)

Sources de types : `tclTypePath.c`, `tclTypes.c`, `tclTypes.h` (champ `listOf` de `TclType`). Pas de patch
noyau ; la structure `TclType` change : recompilation complète.

- **`$P(*)`** d'un produit typé dont tous les champs sont simples (ni somme, ni lien, ni `any`) : un raccourci
  (`FastAllParts`) lit chaque champ comme `$P(champ)` puis assemble comme le chemin général : types tous
  identiques -> `list.T` des contenus, sinon `list.any` des champs typés ; la liste neuve devient le contenu
  sans copie. 2,4 -> 0,7 µs pour un `Sample` de trois champs.
- `TclTypeListOf` garde `list.T` dans `T->listOf` (plus de construction du nom ni de recherche dans la table à
  chaque `$P(*)`).
- **`exemples/cstruct/cstruct.c`** : la voie objet (`cs::stats_obj`) est écrite avec `tclAnnotatedApi.h`
  (`Tcl_AnnotatedGetType`, `Tcl_AnnotatedGetParts`, `Tcl_AnnotatedGetCells`), comme `geo.c` ; en forme
  compacte, les mesures sont lues en place dans les cases. **Recompiler `cstruct.so` / `cstruct.dll`.**
- `exemples/cstruct/bench_cstruct.tcl` : charge `cstruct[info sharedlibextension]` ; mesures `5c` (`$it(champ)`
  dans `expr`) et `5d` (affectation par tuple).
- Mesures (lot de 10 000, ms) : `lassign $it(*)` 15,3 -> 7,4 à 10,6 ; voie objet en forme compacte
  2,5 -> 0,024 ; en forme ordinaire inchangée (2,4 à 2,8 : la cale de `Tcl_AnnotatedGetParts` passe par
  `::tcl::unsupported::content`, qui refait le contenu profond de tout le lot ; une vraie fonction de stub le
  lirait en place).
- Test `t88_parties_produit` : types mixtes, identiques, produit imbriqué, `$P(*.x)`, vue sur une case,
  `lassign`, somme (chemin général), après écriture.

### v16g — set {T}x a b… rapide ; loadFieldNum pour les opérateurs de bits (25 octobre 2026)

Sources de types : `tclTypedVar.c`, `tclTypes.h`. Patchs noyau, en fin de `ORDRE.txt` :
**`expr-champs-bits.patch`** (`tclCompExpr.c`) et **`set-type-local-compile.patch`** (`tclCompCmdsSZ.c`).
Pas d'instruction nouvelle.

- **`set {T}x a b…`** (`TclSetAnnotatedCmd`) :
  - voie rapide pour un produit dont tous les champs sont `int`, `double` ou `string` (sans lien), avec autant de
    valeurs que de champs, toutes nues (ni annotation ni note) : chaque valeur est validée sur place
    (`TclTypeValidate`) et partagée par le contenu (`Tcl_NewListObj` sur `objv`, `TclNewAnnotatedOwn`), sans
    la copie que faisait `TclTypedConformHint` par champ. Au moindre écart (valeur refusée comprise), la voie
    générale reprend tout et donne son message habituel ;
  - voie générale : le contenu privé construit est pris (`TclNewAnnotatedOwn`), plus recopié ;
  - la variable trouvée par `TclObjLookupVarEx` est écrite par `TclPtrSetVar` (plus de seconde recherche du
    nom par `Tcl_ObjSetVar2`) ;
  - le nom sans chemin est l'objet du nom lui-même (plus de copie en chaîne neuve).
- **`set-type-local-compile.patch`** : `TclCompileSetCmd`, dans une procédure, enregistre `x` de
  `set {T}x a…` comme variable locale compilée (nom simple : ni `::`, ni parenthèse). La commande reste
  exécutée à l'exécution ; la recherche du nom évite alors la table de hachage des variables locales.
- **`expr-champs-bits.patch`** : `$a(x)` opérande de `&`, `|`, `^`, `<<`, `>>` et `~` est compilé en
  `loadFieldNum` comme pour l'arithmétique (v16c). Un champ `double` y donne la même erreur qu'avant.
- Mesures (µs par `set`, boucle de 100 000) : `set {point}A 1.0 2.0` 1,3 -> 0,6 ; `set {pi}A 3 zz` (int,
  string) 1,25 -> 0,63 ; les formes générales (`{x}1.0 {y}2.0`, produit de produits) inchangées.
- Test `t89_set_type_rapide` : produit de doubles, int et chaîne, valeur refusée, arité, champs nommés, produit
  de produits, contrat posé, `upvar`, chemin de constructeur, élément de tableau (erreur), valeurs substituées ;
  opérateurs de bits sur un champ, sur un double (erreur), sur un tableau ordinaire, et le nombre
  d'instructions `loadFieldNum` émises.

### v16h — listes de taille fixe en cases : matrices, tableaux à N dimensions (25 octobre 2026)

Sources de types : `tclAnnotObj.c`, `tclTypePath.c`, `tclTypes.c`, `tclTypes.h`. Pas de patch noyau ; la
structure `CNode` (disposition des cases) change : recompilation complète.

- **Disposition** (`CompactCount`, `CompactFill`) : un élément `list(n).T` dont T a une disposition en cases
  (scalaire, produit, ou liste de taille fixe : N dimensions) est un noeud à n enfants identiques, disposé comme
  le tableau C `T[n]` (`CNode.isList`, rang `CNode.index`). Au plus 4 096 noeuds par case
  (`COMPACT_MAX_NODES`). `type def {-compact}m list(3).list(3).double` est accepté ; un produit à champ
  `list(2).double` se range aussi tout entier dans ses cases. Message de refus et
  `tcl::unsupported::compact layout` (parties `i.j`) mis à jour.
- **Lecture** : `TclCompactReadPath` suit aussi les rangs dans la case (`CompactWalk`). `$M(i.j…)` d'une variable
  typée en cases est lu directement (`CompactPathPart`, sans compiler l'index : noms simples séparés par des
  points, portée substituée sans point) ; `loadFieldNum` aussi (`TclTypedFieldNumber`). 0,89 -> 0,23 µs.
- **Écriture sur place** : `set M(i.j…) nombre` (`TclCompactWriteScalar`, `CompactPathWrite`) écrit la case
  quand ni la valeur, ni son contenu, ni son tampon ne sont partagés (une vue vivante tient le tampon) ; la
  valeur est validée par le type de la partie puis encodée à part avant d'être copiée ; sinon le chemin
  général. La variable est réécrite avec la même valeur (traces, contrat). 2,2 -> 0,14 µs.
- **Correction (existait avant)** : `lset L i j v` d'une liste en cases (produits aussi) lisait de la mémoire
  libérée : `TclLsetFlat` garde l'élément i pris dans la liste des éléments fabriquée à la demande, puis
  convertit la liste, ce qui la libère. `AnnotListSetElement` part maintenant d'une liste ordinaire ; le
  résultat est remis en cases au rangement.
- `lindex $M i j` : la ligne vue dans la case est indexée et son élément typé directement
  (`AnnotListIndex`, `TclIsCompactElem`) ; sans cela, l'élément lu dans la case était perdu (trouvé par
  valgrind).
- Mesures : produit de deux matrices 3×3 en Tcl (`$A($i.$k)`, `set C($i.$j)`) 89 -> 33 µs en cases, 113 ->
  75 µs en forme ordinaire, 9 µs pour des listes brutes (`lindex`/`lset`).
- Test `t90_listes_fixes_en_cases` : chaque opération sur une matrice en cases et sur sa jumelle ordinaire
  (lecture, chemins, `end`, `expr`, `foreach`, `lmap`, écriture, `lset`, arité, nombre refusé, tuple,
  partage, chaîne), tableau à 3 dimensions, liste extensible de `list(4).int(u,8)`, produit à champ liste,
  cast, `type binary`, `compact cells`, grande matrice, refus au-delà de 4 096 parties ; écriture sur place :
  vue, copie et éléments parcourus gardés, chaîne refaite, trace, indices calculés, refus et normalisation.
  `t70_compact` et `t72_compact_type` : nouveau texte du message de refus.

### v16i — exemple `exemples/matrices` (C) ; lectures directes depuis une vue et dans une liste ordinaire (26 octobre 2026)

Sources de types : `tclAnnotObj.c` (`TclCompactViewReadPath`, `CompactWalkFrom`), `tclTypePath.c`
(`PlainPathPart`), `tclTypes.h`. Pas de patch noyau.

- **Nouvel exemple `exemples/matrices/`** : `type def {-compact}matrix3 list(3).ligne3` lue et
  fabriquée en C par `tclAnnotatedApi.h` (`Tcl_AnnotatedGetCells` avec le type des lignes,
  `Tcl_AnnotatedCreateCells`) ; un lot `list.matrix3` lu en place comme un tableau `matrix3[n]` ;
  en-tête `mat_types.h` produit par `type {c!}export` et vérifié par `test.tcl` (22 contrôles) ;
  `bench.tcl` (Tcl brut, Tcl typé en cases ou non, C). À compiler : `mat.c`.
- **`$M(i.j)` d'une vue** (une matrice d'un lot, lue par `foreach` ou `lindex`) : lu dans la case
  depuis le noeud de la vue (`TclCompactViewReadPath`), au lieu du chemin général. 10 000
  déterminants en Tcl sur un lot : 176 -> 21 ms.
- **`$M(i.j)` d'une liste typée ordinaire** dont chaque niveau est une liste et la partie un nombre
  (`list.list(3).double`...) : lu en descendant les listes (`PlainPathPart`), sans compiler l'index ;
  au moindre écart (élément annoté, produit, somme, chaîne), le chemin général. Déterminant
  3×3 : 16,7 -> 1,8 µs. Sorties comparées à la v16b (chemin général seul) : identiques.
- Test `t90_listes_fixes_en_cases` : lots en cases et ordinaires lus par `foreach`, par chemin et
  dans `expr`.

### v16j — `type forget` : oublier la définition d'un type (2 novembre 2026)

Sources de types : `tclTypes.c` (`TypeForgetCmd`, `ForgetReaches`, `ForgetKeys`), `tclTypes.h`
(version). Pas de patch noyau.

- **`type forget T ?T ...?`** : le nom redevient libre, un nouveau `type def T` est permis. Rien
  n'est libéré (les types restent dans `d->all`) : les valeurs et les variables déjà typées gardent
  l'ancienne définition, un type distinct du nouveau de même nom ; une variable déclarée garde son
  ancien contrat.
- Caches purgés : types anonymes internés qui mentionnent le nom (`list.T` voit le nouveau `T`),
  instances d'une famille, conversions déclarées dont `T` est la source ou la cible (lambda
  libérée). Une famille oubliée est rangée sous une clé qui ne peut pas être un nom (`\1forgotten\1…`)
  et libérée avec les autres à la destruction de l'interpréteur.
- Refus : type intégré, nom inconnu, type dont se sert un autre type nommé qui reste (« forget
  both ») ; un alias n'est pas un usage. Code d'erreur `TCL TYPE INUSE`, `NAME`, `UNKNOWN`.
- Test `t91_type_forget` ; identique avec `TCL_TYPES_COMPACT=0/1` ; valgrind propre.

### v16k — `TCL_TOKEN_ANNOT` passe de 512 à 2048 (2 novembre 2026)

Patch noyau : `jeton-annot-2048.patch` (`tcl.h` seul). Sources de types : `tclTypes.h` (version).

- La série TIP 759 pour Tcl 9.1 définit `TCL_TOKEN_CMD_IN_EXPR` à 512 (commandes brutes), la
  valeur que prenait `TCL_TOKEN_ANNOT`. La TIP 759 devant être prête la première, c'est le jeton
  d'annotation qui change : 2048, libre des deux côtés (`TCL_TOKEN_INDEX` reste à 1024). Le code
  n'emploie que le nom ; seules `doc/764.md` et `doc/ANNOTATIONS.*.md` citaient la valeur.
- Attention : tous les objets doivent être recompilés (`tcl.h` n'est pas une dépendance de chaque
  `.o` dans le Makefile de Tcl). `maj.sh` le fait (`make clean` après un patch appliqué) ; une
  compilation incrémentale à la main donnait 28 tests faux.
- `tests_tclsh` : les 52 tests avec sortie passent.

### v16l — cast immédiat de `{T}$x` ; étiquettes `{/nom}` (2 novembre 2026)

Patch noyau : `cast-immediat-etiquettes.patch` (`tclCompile.c`, `tclParse.c`, `tclCompCmdsSZ.c`).
Sources de types : `tclAnnotObj.c`, `tclTypedVar.c`, `tclTypes.c` (un message), `tclTypes.h`.

- **Cast immédiat.** Quand le reste d'un mot annoté est une variable et rien d'autre (`{T}$x`,
  `{T}${x}`, `{T}$a(chemin)`), le mot est compilé en `::tcl::annotcast` (et `TclSubstTokens` fait de
  même) : l'annotation est résolue là où elle est écrite, par le résolveur des constructeurs, sans
  contexte. Un type connu valide et caste tout de suite ; l'erreur naît dans la commande qui contient
  le mot, et un `catch` qui l'entoure l'attrape (`catch {concat {int}$s} r` avec `s` = 3.0 rend 1 ;
  avant, l'erreur naissait en écrivant `r` et échappait au `catch`). Un nom inconnu reste une note.
  `{T}[cmd]`, `{T}[(...)]`, `{T}"..."` et `{T}littéral` gardent leur sens : empilés, résolus par le
  constructeur qui les reçoit (lui seul sait si le mot est une valeur ou un nom de variable).
- **Étiquettes `{/nom}`.** Les champs d'un produit et les variantes d'une somme se nomment par une
  annotation locale finie par `:` : `set {pt}a {/age}12`, `set {S}v {/i}5`, `type cast S {/s}x`,
  `set {list.S}L {/i}1 {/s}a`, `set {msg}m(t,body) 1 {/1}$p`. Une étiquette ne peut pas être un type :
  la règle « le contexte du constructeur passe avant les types globaux » disparaît. `{nom}` est
  toujours un type ou une note ; l'ancienne étiquette `{nom}`, quand `nom` nomme un champ ou une
  variante et aucun type, est une erreur qui donne la nouvelle écriture (`TCL TYPE LABEL`).
  Une étiquette est lue par le constructeur qui reçoit le mot, même à travers une commande ; une
  étiquette qu'aucun constructeur ne lit ne se range pas (`TCL TYPE LOCALANNOT`). Une étiquette
  portée par une variable (`set v {age}21`, puis `$v`) n'existe plus. Sur une variable sous contrat
  d'une somme : `set v {S/s}abc`.
- Exemple corrigé au passage : `exemples/executable.tcl` échouait (`type "elf" takes parameters`) :
  `{elf}$V` voulait nommer la variante `elf`, mais `elf` est aussi un type paramétré, qui l'emportait.
  Avec `{/elf}$V`, il va jusqu'au bout (et la forme nom/valeur nue de son hypergraphe est réécrite
  avec des étiquettes).
- Migration : tests (`{champ}` → `{/champ}` dans 33 fichiers), `layout/filebinary.tcl` (sommes et
  référentiels), exemples. Sorties attendues changées, et pourquoi : t45 et t49 H1–H3 (cast
  immédiat), t54, t65, t66, t67, t89 (écriture et messages des étiquettes ; t54 cas 10 : une étiquette
  ne se range pas). Nouveau test `t92_cast_etiquettes`.
- Vérifié : 53 tests avec sortie, identiques avec `TCL_TYPES_COMPACT=0/1` ; sorties des exemples
  identiques à la v16k (sauf `executable.tcl`, qui marche maintenant) ; valgrind propre.
- Reste à traduire : `doc/ANNOTATIONS.{en,de,nl,es,pt,it}.md` et `MANUAL.*.md` (le français et
  `doc/764.md` sont à jour).


### v16m — piste B : une annotation expire avec la commande qui reçoit le mot (3 novembre 2026)

Patch noyau : `piste-b-expiration.patch` (`tclBasic.c`, `tclCmdAH.c`, `tclCmdIL.c`,
`tclCompCmds.c`, `tclCompCmdsGR.c`, `tclCompile.c`, `tclCompile.h`, `tclDictObj.c`, `tclExecute.c`,
`tclParse.c`, `tclVar.c`). Sources de types : `tclAnnotObj.c`, `tclTypedVar.c`, `tclTypes.c`,
`tclTypes.h`.

- **Plus de cast immédiat.** Celui de `{T}$x` (v16l) et celui de `{list}`/`{dict}` sur une valeur
  typée (v15) sont retirés : `::tcl::annotate` et `TclSubstTokens` ne font qu'annoter.
  `set {int}$nom 5` et `set {int}[set nom] 5` déclarent de nouveau la variable nommée.
- **Expiration.** Une annotation n'agit que sur la commande qui reçoit le mot. Les valeurs annotées
  par un mot sont inscrites (`TclAnnotRegisterFresh`) ; une commande qui a un mot annoté est
  encadrée par deux instructions nouvelles, `annotMark` … `annotExpire` (`CompileCommandTokens`),
  et `TclEvalEx` fait de même pour un script non compilé ; la sortie d'un bytecode fait expirer ce
  qu'il a inscrit (`return {T}$x`, une commande sortie en erreur). Expirer change **en place**
  l'état de l'objet (partagé par ses copies) : texte brut et notes en attente deviennent des notes
  expirées, sous une marque (un élément vide de la liste des notes), affichées mais jamais résolues ;
  une étiquette `{/nom}` ou une annotation locale disparaît. Une valeur neuve d'un constructeur qui
  garde une note en attente est inscrite aussi : la note rangée par `set v {mm}5` expire avec `set`.
  Les notes expirées suivent la valeur construite (`TclAnnotKeepExpired`).
- **Les boucles reçoivent leurs listes.** `foreach`, `lmap`, `dict for`, `dict map` résolvent
  l'annotation de leurs listes et dicts (`foreach {x y} {list}$p`). Compilées, le mot `{T}mot`
  est compilé en sa valeur suivie de l'instruction nouvelle `annotCast`, qui la caste une fois vers
  `T` sans fabriquer de valeur annotée (`TclAnnotCastText`) ; sinon la commande résout
  (`TclAnnotSettleValueArg`). Les littéraux sont vérifiés aussi : `foreach x {list.int}{1 a}`
  échoue (la v16l le laissait passer). `annotSettle` (résoudre une valeur déjà annotée) est
  définie mais pas émise. `lassign` aussi (sa
  compilation en ligne laisse la place à la commande quand un mot est annoté).
- **Listes typées.** `lappend`, `lset`, `linsert`, `lreplace` sur une variable typée résolvent
  l'annotation de l'élément reçu (`lappend A {string}x` dans une `list.any`), sauf une étiquette,
  lue plus loin comme avant.
- **`type {T}mot`** : le cast explicite, écrit comme une annotation. `type` à un seul argument
  annoté résout l'annotation comme un constructeur sans contexte (`TclAnnotCastWord`) :
  `type {int}$s`, `type {list}$p`, `type {int}[cmd]`, `type {int}[(2 + 3)]`. Un nom inconnu, une
  annotation locale : erreur.
- Coût : deux instructions par commande qui a un mot annoté ; un inscrit que plus rien ne tient
  part sans expirer. `set {pt}p 1 2` dans une boucle : comme la v16l (≈ 0,6 µs) ;
  `foreach {a b} {list}$p {}` (la commande entière, cast compris) : 0,8 µs en v16l, 0,7 µs ;
  `foreach {x y} {list.int}$L {}` : 1,4 → 0,8 µs.
- Atomicité des produits gardée : `foreach {x y} $p` ne déplie pas un produit (`llength $p` vaut
  1) ; on écrit `{list}$p`.
- Sorties attendues changées, et pourquoi : t28 (`forget` dans le message, oublié en v16j) ; t45
  (cast par `type`, `list` ne caste plus), t48 (`apres_def` : une note expirée reste une note), t49
  (V10–V12b, H1–H6, E : notes expirées), t55 et t59 (`type {list}$p` au lieu de `llength {list}$p`,
  `type get {list.point}$P`), t92 (première partie : plus de cast immédiat). Nouveau test
  `t93_piste_b`.
- Vérifié : 71 tests avec sortie ; mêmes sorties avec `TCL_TYPES_COMPACT=0/1` ; sorties des
  exemples identiques à la v16l ; valgrind propre (sauf `executable_pe.tcl`, comme avant) ;
  `make test` : 61 échecs, exactement ceux de la référence (51 090 tests, 45 056 passés).
- Reste à traduire : `doc/ANNOTATIONS.{en,de,nl,es,pt,it}.md` et `MANUAL.*.md` (le français et
  `doc/764.md` sont à jour).

### v16n — sommes disjointes, à déduction, strictes ; options multiples (4 novembre 2026)

Pas de patch noyau. Sources de types : `tclTypes.c`, `tclTypes.h` (`TclType` gagne `sumMode`, en
fin de structure).

- **`type is {disjoint?}S`** : les paires de variantes de la somme `S` qui peuvent accepter une
  même valeur (vide : disjointe). Analyse prudente sur la définition (`MayOverlap`) : `string`,
  `any`, `var` acceptent tout ; un scalaire est une liste d'un élément ; une liste extensible
  accepte la liste vide, qui est aussi un dict vide ; une variante littérale est validée contre
  l'autre variante.
- **`type def {-strict}S`** : la variante d'une valeur nue n'est jamais devinée (`value "5" names
  no variant of the strict sum S: write {/i}value or {S/i}value`, code `TCL TYPE STRICT`). Une
  valeur déjà typée, une étiquette, le nom de la variante dans le type passent ; une variante
  littérale se nomme par sa valeur ; dans une variable typée, la variante courante reste.
  **`type def {-deduce}S`** : la plus stricte gagne (le comportement d'avant). **`type is
  {strict?}S`**.
- **Avertissement** : une somme qui se recouvre, définie sans `{-strict}` ni `{-deduce}` (et sans
  sélecteur binaire), écrit sur `stderr` `warning: type def S: variants i and s can take the
  same value (type is {disjoint?}S); write {-deduce}S to keep the deduction, or {-strict}S`.
- **Options multiples** : `{-compact,-strict}`, dans la syntaxe des notes (`LocalWords` →
  `SplitOptions` : `,` sépare, `.` descend, `=` donne une valeur, `(…)` regroupe, `"…"` cite ;
  chaque option est rendue à plat, `{-a.(b=1,c=2)}` → `-a.b=1`, `-a.c=2`). Les options de
  `type def` n'ont pas encore de sous-option (erreur explicite). `{-strict}` et `{-deduce}` :
  seulement sur une somme, et pas ensemble.
- Sommes des tests et des exemples qui se recouvrent : annotées `{-deduce}` (sorties
  inchangées) ; `bloc` et `segment` de `exemples/texte_enrichi` : `{-strict}` (la ligne
  « bloc inconnu » de son `test.out` devient l'erreur voulue). Sur 94 sommes des tests et
  exemples, 59 disjointes.
- Sorties attendues changées : t72 (messages des options et des questions). Nouveau test
  `t94_sommes_strictes`.

### v16o — variantes construites par leurs champs ; `type def NOM` (4 novembre 2026)

Pas de patch noyau. Sources de types : `tclTypedVar.c`, `tclTypePath.c`, `tclTypes.c`,
`tclTypes.h`.

- **Une variante dont le type est un produit se construit par ses champs** :
  `set {segment.lien}s {/cible}$u {/contenu}$c` (étiquettes, ordre libre, défauts),
  `set {segment.lien}s $u $c` (positionnel). Avant : `a sum value takes exactly one argument`.
  Un seul argument sans étiquette reste la valeur entière (la liste des champs).
  `TclSetAnnotatedCmd` construit le produit de la variante, puis la valeur prend la variante.
- **Chemin à travers une somme** : `set {segment}s(lien.(cible,contenu)) $u $c`,
  `set {segment}s(lien.cible,lien.contenu) …`, calculable (`set {segment}s($v.($ch)) {*}$vals`) ;
  aussi une somme champ d'un produit (`set {P2}r(n.i,m) 4 5`). `ConstructLevel` (tclTypePath.c)
  a un cas somme : le premier pas choisit la variante (une seule : sinon `a value of S has one
  variant`), la suite construit son type ; `TclTypePathConstruct` rend la variante.
- **`type def NOM`** (sans définition) rend la définition dans la syntaxe de `type def`, relisible
  (testé) : `type def pt` → `{double}x ?= 0; {double}y` ; `type def segment.lien` → `{string}cible;
  {list.segment}contenu` ; `type def pt.x` → `double`. Un type nommé s'écrit par son nom ; les
  variantes d'une somme sortent dans l'ordre interne (triées) ; les options (`{-strict}`) ne font
  pas partie de la définition (`type is {strict?}S`).
- Messages : le produit anonyme d'une variante est nommé `S/v` (`unknown field "href" in
  segment.lien`, au lieu de `prod<cible:string;…>`) ; `unknown field "taille"` sans le `:` de
  l'étiquette (t92).
- La leçon 3 du texte enrichi était dépassée : le chemin d'un **produit** se calcule déjà
  (`set {style}s([join [dict keys $args] ,]) {*}[dict values $args]`) ; `te::style` n'a plus
  d'`eval`. Le gabarit construit chaque balise par un chemin calculé à travers `segment`, sans
  table (`te::variantes` retirée) ; ses messages viennent du type (`[marque@style=surligne]: value
  "surligne" matches no variant of nomstyle`) ; une balise inconnue se reconnaît par
  `type def segment.$nom`.
- Sorties attendues changées : t92 (message `unknown field`). Nouveau test `t95_variantes_produits`.
- Vérifié : 73 tests avec sortie ; mêmes sorties avec `TCL_TYPES_COMPACT=0/1` ; exemples
  inchangés ; démo du texte enrichi ; valgrind propre (sauf `executable_pe.tcl`).
- Patch noyau `annot-fallthrough.patch` (v16o) : un `break;` après `NEXT_INST_F` à la fin des
  instructions `annotMark`, `annotExpire`, `annotSettle`, `annotCast` (comme le reste de
  `tclExecute.c`) : plus d'avertissement `-Wimplicit-fallthrough` (signalé sous MinGW64).

### v16p — procédures typées (5 novembre 2026)

Patch noyau `procs-typees.patch` (après `annot-fallthrough.patch`) : `tclInt.h`, `tclProc.c`,
`tclExecute.c`, `tclCmdIL.c`. Sources de types : `tclTypes.c`, `tclTypes.h`.

- **La liste d'arguments est un produit** : `proc {pt}decale {{pt}p; {double}dx ?= 0; {double}dy
  ?= 0} {…}`. Chaque champ devient une variable locale sous contrat ; `?= v` / `?= [cmd]` (évalué
  dans la procédure, peut lire les champs précédents) ; à l'appel, positionnels puis étiquettes
  `{/dy}5` ; un dernier `{list.T}args` reçoit le reste ; `{var.T}n` lie `n` à la variable de
  l'appelant (upvar automatique, valeur courante vérifiée). Messages : `wrong # args: should be
  "decale p ?dx? ?dy?"`, `missing argument "p"`, `argument "dx" given twice`, `positional argument
  "…" after labelled arguments`, `unknown argument label {/zz}: must be p:, dx: or dy:`,
  `argument "dx": expected floating-point number but got "abc"`.
- **Types écrits dans la signature** : `{{double}x; {double}y}p` (produit anonyme : une liste nue
  est vérifiée et devient le champ ; les messages le nomment par son texte, pas `prod<…>`). Un
  champ produit dont tous les champs ont un défaut est facultatif (absent : ses défauts) ; une
  liste incomplète reste refusée, comme pour `set {T}x {50}`.
- **Type de retour** : `proc {T}nom` ; le résultat d'un retour normal (fin du corps, `return`
  de niveau 1 et de code ok) est casté en `T` ; erreur `return value {T}: …` (les options du
  `return` sont oubliées). Erreur, `break`, `return -level 2`, `tailcall`, `yield` passent sans
  cast. `return {U}$x` n'est qu'une note locale (elle expire avec le corps) : pas de cumul.
- **Étiquettes de retour** : type de retour somme, `return {/point}$z` choisit la variante
  (`{-strict}` l'exige) ; `label {/zz} on a return value: R has no variant "zz"`, `… the return
  type int is not a sum`. `proc {S/v}f` : toujours la variante `v`.
- **Introspection** : `type proc nom` → `args {…} return T` ; `info args` rend les champs,
  `info default` leurs défauts (`[cmd]` pour un défaut calculé).
- **Compatibilité** : une liste Tcl valide reste classique (`{a {b 2} args}`, `{a;}`) ; typée si
  ce n'est pas une liste et qu'elle a un `{T}nom` (sinon l'erreur classique, `unmatched open brace
  in list` : proc-old-5.4), ou si elle a des `;` et se lit comme un produit. Une procédure
  classique peut avoir un type de retour.
- Mise en œuvre : `Proc` gagne un champ `typedSig` (à la fin ; seul `tclProc.c` alloue un `Proc`).
  `Tcl_ProcObjCmd` lit la signature (`TclTypedProcSig`) et crée la procédure avec la liste
  `args` ; `InitArgsAndLocals` lie les champs à la fin (`TclTypedProcBind` : la locale `args` est
  défaite, chaque champ déclaré comme `X is T = v`) ; la sortie de TEBC, pour le bytecode du corps
  de la procédure et avant l'expiration des annotations, appelle `TclTypedProcReturn` (une
  étiquette en attente est encore lisible) ; `TclProcCleanupProc` libère la signature,
  `DuplicateProc` la partage.
- Coût d'appel (`exemples/bench_procs.tcl`, µs) : typée 1,15 ; la même procédure classique avec
  tous les contrôles écrits à la main 1,17 ; sans contrôle 0,47 ; classique qui rend un `pt` par
  `type {pt}[…]` 2,27 ; une étiquette ajoute ~0,5. Le cast de retour d'une valeur déjà du bon
  type est gratuit.
- Sorties attendues changées : t28, t93 (la liste des sous-commandes de `type` gagne `proc`).
  Nouveau test `t96_procs_typees`. `make test` : mêmes échecs que la référence.

### v16q — options et drapeaux des procédures typées (5 novembre 2026)

Pas de patch noyau. Sources de types : `tclTypes.c`, `tclTypeParse.c`.

- **Option** : un champ dont le nom commence par `-` (`tclTypeParse.c` accepte `{int}-index` : un
  `-` puis un nom collé à l'accolade). Les options se donnent au début de l'appel, jusqu'au premier
  mot qui n'en est pas une ou `--` ; préfixe unique accepté ; un nombre négatif (`-5`) termine les
  options ; la locale perd le `-`.
- `{flag}-x` : drapeau, locale 1/0 (`flag` : type prédéfini, un entier). `{T}-x ?= v` : option à
  valeur ; absente et sans défaut, la locale reste indéfinie.
- **Exclusives** : une somme `{"ascii", "dictionary", {string}command}-mode ?= ascii` ; une option
  par variante (littéral : sans valeur ; typée : une valeur), plus `-mode NOM` ; la locale `mode`
  reçoit le nom de la variante, la locale `command` sa valeur ; `options -ascii and -integer are
  exclusive`. Le défaut doit nommer une variante (vérifié à la définition).
- **Dépendantes** : une variante produit `{{string}cmd; {int}-depth ?= 1; {flag}-follow}command` :
  ses champs sans `-` suivent l'option (`-command ls`), ses champs `-x` sont des options valides
  seulement avec elle (`option "-depth" requires -command`) ; tous deviennent des locales.
- **Groupe** : `{T}-o`, `T` un produit : ses champs sont les options (un champ somme donne ses
  variantes), la locale `o` est une valeur de `T`. (Choix : `{T}-o` plutôt qu'un mot-clé
  `options.T` — le `-` du champ dit déjà « options ».)
- Une option définie deux fois est refusée à la définition. Messages à la manière de
  `Tcl_GetIndexFromObj` (`bad option`, `ambiguous option`, liste triée).
- `info default` d'un drapeau : `1` et `0`.
- `--` : termine les options (zone des options seulement, en entier) ; rappelé comme dans `regexp`
  par `bad option "-zz": must be …, -unique or --` et dans l'usage (`… ?--? l`). Une procédure
  sans option ne le traite pas à part.
- Accélérations (toutes les procédures typées) : la valeur typée du défaut d'une option (et du
  drapeau donné) est faite une fois et partagée (refaite si les types changent) ; `X is T = v`
  et la liaison d'un argument `{list…}`/produit/dict convertissent la source en liste une fois,
  au lieu de relire sa chaîne à chaque appel ({list}l : 0,96 -> 0,64 µs) ; plus de
  `TclStackAlloc` dans la liaison.
- Mesures (`exemples/bench_options.tcl`) : `trier -dec -index 1 -integer $L` 2,2 µs contre 3,3 µs
  pour la même analyse écrite en Tcl ; sans option 1,5 contre 1,1 µs.
- Nouveau test `t97_options`. Vérifié : 75 tests, mêmes sorties en forme compacte ; `make test`
  : mêmes échecs que la référence ; valgrind propre.

### Exemple `exemples/tcllib_geometry` (5 novembre 2026)

tcllib math::geometry 1.4.2 (`geometry.tcl`, 52 procédures) reformulé avec les procédures typées
et les corps en expressions ; `geometry_circle.tcl` et `geometry_ext.tcl` de tcllib, inchangés,
l'appellent. `run_tests.tcl` : les 210 tests de tcllib passent (résultats identiques au
caractère près). Code : 289 lignes contre 633 (−33 % en caractères). Vitesse (`bench.tcl`) :
environ 2× plus lent, 1,1 à 1,5× avec des arguments déjà typés ; causes mesurées (liaison des
arguments faits de listes, enveloppement des éléments d'une `list.double` avant une boucle,
affectations à des locales typées) et leçons (produits atomiques : les procédures publiques
rendent des listes nues ; pas d'espace de noms pour les types) dans son `LISEZMOI.md`.

Ajout (5 novembre) : `geom.c` + `geometry_c.tcl`, le cœur de calcul en C à la manière de
`matrices` : structures C données par `type {c!}export point line` (`geom_types.h`), fonctions
`geom_*` en C pur (symboles exportés), 15 commandes Tcl qui prennent la place des procédures
lourdes ; un polygone en cases (`{-compact}` list.double) est lu en place
(`Tcl_AnnotatedGetCells`). Les 210 tests de tcllib passent aussi sur cette variante (l'arithmétique
entière de `expr` est reproduite). Vitesse : 4 à 300 fois tcllib sur les polygones ; en cases,
`areaPolygon` d'un polygone de 1 000 sommets 0,93 µs contre 193 µs.

### v16r — dépliage : `{*}T`, `{**}T` (5 novembre 2026)

Pas de patch noyau. Source de types : `tclTypes.c`.

- `proc {{*}T}nom` : le résultat est vérifié comme un `T` (le cast de retour de la v16p), puis
  rendu **déplié** en données Tcl ordinaires : `{*}` une liste des valeurs (comme `$P(*)`, le
  contenu profond), `{**}` un dict des noms et des valeurs (`DictUnfold`). En profondeur : produit
  de produits → liste de listes / dicts imbriqués ; `list.point` → liste de listes ; somme → le
  contenu de sa variante (`{**}` : `{variante valeur}`, une variante littérale reste elle-même) ;
  une liste en cases rend ses doubles.
- `type {{*}T}mot`, `type {{**}T}mot` : le cast explicite, déplié (`CastWordUnfold`).
- `type proc nom` rend `return {*}point`.
- Le préfixe n'est lu qu'en tête d'une annotation de livraison (`UnfoldPrefix`).
- Appliqué à `exemples/tcllib_geometry` : les procédures qui rendent un point (`p`, `+`, `-`,
  `s*`, `v`, `h`, `conjx`, `conjy`, `direction`, `between`, `movePointInDirection`,
  `findClosestPointOnLine`, `findClosestPointOnLineSegment`), une ligne (`rect`), deux points
  (`nwse`), une intersection (`{{point}at, "coincident", "none"}`) ou un point trouvé
  (`{{point}at, "none"}`) déclarent `{*}T` : leur résultat est vérifié et rendu en liste. Les 210
  tests de tcllib passent (Tcl et C). Coût de la vérification au retour : 0,3 à 0,9 µs par appel
  (`p 1 2` : 0,99 → 1,46 µs ; `findLineIntersection` : 2,37 → 3,24 µs).
- Nouveau test `t98_depliage`. 76 tests ; mêmes sorties en forme compacte ; valgrind propre.

### v16s — optimisations (5 novembre 2026)

Patch noyau `procs-typees-locales.patch` (après `procs-typees.patch`) : `tclProc.c`. Sources de
types : `tclTypes.c`, `tclTypes.h`, `tclAnnotObj.c`, `tclTypedVar.c`.

- **Liaison des arguments** : les champs d'une signature typée deviennent des locales compilées
  (`AddTypedLocals`, appelée par `TclProcCompileProc` à chaque compilation du corps, après la
  remise à zéro des locales) ; la liaison les trouve par leur indice (`FieldVar`, l'objet nom
  tenu par une référence : l'égalité des pointeurs suffit). Le type de chaque champ est résolu une
  fois par génération des types. `InitArgsAndLocals` ne fabrique plus la liste `args` pour une
  signature typée (`TclTypedSigTakesWords`). `int`/`double` vérifiés directement ; un produit de
  scalaires donné en liste vérifié champ par champ (`ScalarProductQuick`).
- **Retour** : même chemin rapide ; `{*}T` d'un produit de scalaires rend la liste telle quelle.
- **Listes de scalaires simples** (`list.int`, `list.double`, `list.string`, ni nominaux ni
  binaires) : leurs éléments ne sont plus enveloppés dans le contenu (`AnnotWrapElems`) ;
  `foreach`, `lmap` parcourent le contenu nu (`TclAnnotIterList`), `lassign` (le reste) et
  `lrange` rendent des éléments nus ; `lindex` et `$L(i)` restent typés. **Changement visible** :
  `foreach x $L {type get $x}` rend `""` (t55, t88, t93 : sorties mises à jour).
- `lrange` sur une liste typée ne traite plus que la tranche (`AnnotListSlice`) : `lrange $L end-1
  end` sur 2 000 nombres, 184 µs → le coût de la liaison seule.
- **Écritures sous contrat** (`TclTypedVarPrepareWrite`) : une valeur déjà du type du contrat,
  sans note, est rangée telle quelle ; un nombre nu sous contrat `int`/`double` sans copie
  (`MakeTyped`).
- `AnnotWrapElems` : un seul remplacement de la liste pour plusieurs éléments.
- La table des cases « soi-même » des scalaires annotés est gardée dans une variable propre au
  thread (libération d'une valeur annotée sans `Tcl_GetThreadData`), oubliée par un gestionnaire
  de fin de thread.
- Mesures (µs) : 5 arguments scalaires 1,14 → 0,68 (classique 0,23) ; 2 points 0,86 → 0,56 ; boucle
  sur 2 000 nombres typés 272 → 111 (classique 97) ; `intervalsOverlap` en expression 2,73 → 1,92 ;
  retour `{*}point` 0,95 → 0,60. `exemples/tcllib_geometry` : polygones de 1 000 sommets à parité
  avec tcllib (`areaPolygon` 435 → 209 µs, tcllib 192 ; `pointInsidePolygon` 441 → 222, tcllib
  248).
- Vérifié : 76 tests ; mêmes sorties en forme compacte ; tests de tcllib (Tcl et C) ; `make test`
  : mêmes échecs que la référence ; valgrind propre.

### v16t — une chaîne est un scalaire, un produit un conteneur (5 novembre 2026)

Sources de types : `tclAnnotObj.c`. Aucun patch noyau.

La « règle B » (v15) rendait atomique toute valeur typée, produits compris, pour qu'une chaîne
typée ne soit jamais relue comme une liste. L'atomicité des produits violait EIAS : deux valeurs
de même chaîne avaient deux structures (`concat $P $P` donnait `{1 2} {1 2}` pour un `point`,
`1 2 1 2` pour la liste `{1 2}`). Voir `doc/CARTOGRAPHIE-EIAS.md`.

- **Vue liste** (`AnnotListView`) : un produit se déplie, comme `list` et `dict` ; un scalaire
  typé (chaîne, nombre, littéral d'une somme), un lien restent UN élément. Une somme prend la
  nature de sa variante active.
- **Type d'un élément par indice** (`AnnotListElemTypeAt`) : `list.T` → T ; produit → le type du
  champ. Les champs sont enveloppés dans leur type à la lecture (`AnnotWrapFields`), sauf les
  champs `int`/`double` simples, rendus nus comme les éléments d'une `list.double` ; `lindex` les
  type à la demande.
- **`list.string`** : ses éléments ne sont plus rendus nus dans les parcours (v16s) ; nus, ils
  étaient relus comme des listes dans une boucle imbriquée (`foreach r $M {foreach s $r …}`
  découpait `{hello world}`). Restent nus : `list.int`, `list.double`.
- **Changements visibles** : `llength $P` vaut 2 pour un `point` ; `lassign $P x y`,
  `foreach {x y} $P`, `{*}$P`, `concat`, `join`, `lmap` voient les champs ; `lset P 0 5` écrit le
  champ `x` sous contrat ; `lappend P 3` est refusé (`point needs 2 values but got 3`). Sorties
  mises à jour : t51 (le message attendu de `lreplace $faux 0 0 5` porte maintenant sur le champ
  `n`), t55, t81, t98 ; t18 et t19 (sans sortie attendue, en échec depuis la v16s) corrigés et
  dotés d'un `.out`. Nouveau test t99_produits_ouverts.
- **Exemples** : `tcllib_geometry/geometry.tcl` sans `{*}` (18 procédures), `geom.c` lit les
  produits typés par `Tcl_ListObjGetElements` ; `executable.tcl` affiche maintenant les noms des
  sections (`lindex $s 0` rendait la section entière).
- Mesures : la géométrie sans `{*}` va à la même vitesse ; le C sur des points typés est deux fois
  plus rapide (`distance $A $B` 0,90 → 0,41 µs, `findLineIntersection` 1,08 → 0,62).
- Vérifié : 79 tests ; mêmes sorties en forme compacte ; tests de tcllib (Tcl et C) ; `make test`
  : mêmes échecs que la référence (61) ; valgrind propre (sauf `executable_pe`, comme avant).

### v16u — espaces de noms des types, durée de vie des descripteurs (5 novembre 2026)

Sources de types : `tclTypes.c`, `tclTypes.h`, `tclTypesInt.h`, `tclAnnotObj.c`,
`tclTypeParse.c`, `tclTypeGeneric.c`. Aucun patch noyau (les champs `nsId`, `resolverEpoch`,
`commandPathArray`, `refCount` de `Namespace` existent déjà dans `tclInt.h`).

- **Rangement** : `type def NOM` qualifie le nom par l'espace courant (`TclTypesQualify`) ; la
  table des noms garde `::geom::point` pour un type d'espace, `point` pour un type global ; les
  familles de même (`::geom::grille`). Un nom prédéfini ne se redéfinit pas dans un espace.
- **Résolution** (`TclTypesFindName`) : `::a::b` tel quel ; `a::b` dans l'espace courant puis
  global ; `b` dans l'espace courant, son `namespace path`, puis global. Utilisée par
  `TclTypesResolve`, les familles (`TclTypesFindGeneric`, qui prend maintenant l'interpréteur),
  `type forget`, `type convert`, le contrôle des noms de variantes et de paramètres. Sans type
  d'espace (`nNs == 0`), un nom simple ne coûte qu'une recherche, comme avant.
- **Contexte** (`d->ctxNs`) : le corps d'une famille se lit dans l'espace de la famille
  (`TclTypesCompileIn`), la signature d'une procédure dans l'espace de la procédure
  (`TclTypedProcSig` calcule l'espace par `TclGetNamespaceForQualName`, comme `proc`).
- **Caches** : la génération rendue par `TclTypesGeneration` mêle, quand il existe des types
  d'espace, l'identifiant de l'espace courant et son `resolverEpoch` (changé par `namespace
  path`) ; le mémo des textes analysés (`d->parsed`) préfixe sa clé de même.
- **Suppression d'un espace** : la table tient une référence sur chaque espace qui a des types
  (`TypeNs`) ; `TclTypesSync`, appelée par la résolution et la génération, voit un espace mort
  (`nsId` changé, `NS_DYING`/`NS_DEAD`), retire ses noms, ses familles (gardées sous une clé
  interne pour leurs instances) et ses règles `type convert`, et change la génération.
- **Lexique** : un nom de type peut contenir `::` (`TclTypeNameSpan`) et commencer par `::`.
- **C** : `type {c!}export` nomme la struct par le dernier mot ; collision → nom qualifié
  (`geom_point`).
- **Durée de vie** : `TypeData` a un compteur (`refs`) : 1 pour l'interpréteur, plus un par
  référence de type (`typeref`, qui a maintenant une procédure de libération) et par tampon de
  cases. `DeleteData` (suppression de l'interpréteur) libère ce qui peut contenir des valeurs
  (défauts, arguments des familles, règles de conversion : sinon un cycle) et ne libère la table
  qu'à la dernière référence (`FreeTypeData`). La table des références internées
  (`DeleteRefData`) vide `tp->refCache` avant de libérer ses objets. `TclType` a un champ `owner`.
- **Migration** : `binaliases.tcl` nomme ses alias `::u8`… (il les définissait dans
  `::binaliases`) ; `cstruct.tcl` nomme `::Sample` ; `texte_enrichi/modele.tcl` compare
  `[namespace tail [type get $b]]` ; `tcllib_geometry` met ses types dans `::math::geometry`
  (`bench.tcl` : `namespace path ::math::geometry`). Sorties : les noms qualifiés de
  `texte_enrichi`. Nouveau test t100_espaces_types.
- Mesures : appel d'une procédure typée d'espace ou globale, `set {pt}q 1 2` : mêmes temps
  qu'en v16t.
- Vérifié : 80 tests ; mêmes sorties en forme compacte ; tests de tcllib (Tcl et C) avec les
  types dans `::math::geometry` ; `make test` : mêmes échecs que la référence (61) ; valgrind
  propre (sauf `executable_pe`, comme avant), y compris des valeurs (simples, en cases, sommes,
  défauts typés) qui survivent à `interp delete`.

### v16v — chemins compilés, lecture typée rapide (6 novembre 2026)

Aucun changement de sens : mêmes résultats, mêmes types, mêmes messages. Deux patchs noyau
(après `procs-typees-locales.patch`) : `expr-fonctions-champs.patch` (`tclCompExpr.c`) et
`execute-lecture-typee.patch` (`tclExecute.c`). Sources de types : `tclTypePath.c`,
`tclAnnotObj.c`, `tclTypes.h`.

- **Le chemin compilé est gardé.** Un index composé (`a.x`, `a,b`, `0:1`, `b.(x,y)`)
  passait à chaque lecture par l'analyseur à opérateurs (`ParseIndex`, de la famille de celui
  d'`expr`), puis le résultat était jeté. Il est maintenant gardé dans l'objet index : un
  littéral du bytecode prend le type `typepath` ; un index aux portées substituées le garde à
  côté de ses portées ; un index fabriqué à chaque fois (`$s($k.x)`) le retrouve dans une
  table par thread, par son texte. Un compteur de références protège le chemin pendant la
  lecture.
- **Le champ est retrouvé sans comparer de noms.** Pour `$p(x)`, l'objet index garde la
  dernière paire (type, indice du champ), revérifiée par le pointeur du type et le nom.
- **Pas d'enveloppe aux étapes intermédiaires.** `$s(a.x)` descend dans les contenus à travers
  les produits et les listes simples ; seul le résultat reçoit son type.
- **`lindex`, `lassign` sur une valeur typée.** `listIndexImm` lit l'élément directement dans
  le contenu d'un produit ou d'une liste typée (`TclAnnotFastIndex`), sans passer par la
  longueur puis l'index de la liste abstraite. Un nombre simple d'un produit est typé une fois
  dans le contenu privé.
- **Ranger une valeur typée dans une variable sans contrat** se fait directement
  (`storeScalar`), comme le faisait déjà `foreach` : rien à résoudre pour une valeur réglée
  (référence de type, sans note).
- **Les fonctions mathématiques** (`max($p(x), $p(y))`, `hypot(...)`) lisent `$p(x)` comme
  nombre (`loadFieldNum`), comme les opérateurs.

Mesures (`exemples/tutoriel/chemins.tcl`, ns par accès, avant → après) :

| accès | v16u | v16v |
|---|---:|---:|
| `lindex $l 0 0`, liste ordinaire (référence) | 42 | 43 |
| `$p(x)` | 78 | 65 |
| `lassign $p x y`, point typé | 389 | 66 |
| `$s(a.x)` | 869 | 111 |
| `$g(0.x)` | 1010 | 107 |
| `$s(a,b)` | 1185 | 503 |
| `$s(b.(x,y))` | 1716 | 580 |
| `$g(0:1)` | 1234 | 747 |

Les chemins qui fabriquent une valeur (`a,b`, une tranche) restent plus chers : ils
construisent une liste neuve et la typent. Dans le tutoriel, l'étape 2 passe de 1,3–1,9 à
1,2–1,6 fois le temps de l'étape 1 (`boite` : 1,74 → 1,18). Nouveau test
`tests_tclsh/t101_chemins_caches.tcl` : le même index lu sur des types différents, après une
erreur, substitué, écrit, réutilisé ailleurs.

### v16y — la mise au point par les notes : `type debug` (6 novembre 2026)

Pas de patch noyau. Sources de types : `tclAnnotObj.c`, `tclTypes.c`, `tclTypes.h`, et le nouveau
`tclTypeDebug.h` (généré depuis `tclTypeDebug.tcl`). Nouveau test `t103_type_debug.tcl` ; t28 et t93 : la liste des sous-commandes de `type` gagne `debug`.

- **Notes d'instrument.** Un texte `@nom` n'est jamais un type : `TclTypeParse` le refuse avec le
  code `UNKNOWN` (« is an instrument note, not a type »), `ClassifyAnnotRaw` le classe en note.
  C'est donc une note ordinaire, qui suit la valeur (et pas une annotation locale, ce que le
  caractère `@` aurait donné). `set {@trace}x 1` : erreur (un nom de variable veut un type).
- **`type debug on`** pose `Tcl_CreateObjTrace2(interp, 0, 0, …)` : niveau 0, sans
  `TCL_ALLOW_INLINE_COMPILATION`, donc aucune commande n'est mise en ligne tant que la trace est
  posée, et chacune passe par `TypeDebugTrace`. Celle-ci lit les notes (`PendingOfEx`) des
  arguments annotés ; pour une note `@…`, elle appelle le crochet `CMD note mots indice`
  (`TCL_EVAL_DIRECT`, état de l'interpréteur sauvé et rendu, garde `busy` : le crochet tourne sans
  trace). Une erreur du crochet empêche la commande. `type debug next` (champ `stepNext`) appelle
  le crochet à la commande suivante, quelles que soient ses notes, avec la note `@next` et
  l'indice 0 : c'est le pas à pas, et un point d'arrêt écrit dans le code.
- **Le crochet par défaut** `::tcl::typedebug::hit` (script C `typeDebugScript`, chargé par
  `type debug on`) : une ligne par passage (note, commande, nom du paramètre quand c'est une
  procédure, valeur abrégée, `fichier:ligne` par `info frame`, procédure appelante) ; pour
  `@step` et `@next`, une invite sur stdin (`c s r o q w v p`, ou une commande Tcl exécutée par
  `uplevel 1` là où l'on est arrêté).
- **Proto-types.** Pendant la trace, une note qui n'est pas un type (`ANN_UNKNOWN`) est
  inventoriée dans une table `nom -> Proto` (`count`, `where` de la première vue, jusqu'à quatre
  commandes, jusqu'à trois valeurs distinctes avec leur lieu). `type debug notes` rend
  l'inventaire en dict, avec un `status` : `note`, `ok` ou `mismatch` (les valeurs vues sont
  validées par `TclTypeValidate` contre le type défini depuis) ; `type debug report` le met en
  texte et propose, pour un nom qui n'est pas un type, le nom de type le plus proche
  (distance d'édition, `TclTypesNames`) ; `type debug clear` le vide.

- **Conditions et console.** Le crochet par défaut est écrit en Tcl dans `tclTypeDebug.tcl` et
  mis en chaîne C dans `tclTypeDebug.h` par `gen_typedebug.tcl` (les deux sont livrés ; `maj.sh`
  copie `tclTypeDebug.h` et touche `tclAnnotObj.c`, que le Makefile ne sait pas en dépendre).
  `type debug when NOM EXPR` : la note `@NOM` ne se signale que si `EXPR` est vraie (`$value`,
  `$cmd`, `$arg`, `$hits`). `type debug console` : une fenêtre Tk (pile, variables du cadre
  choisi avec type et notes, journal, ligne de commande). Les gestionnaires d'événements Tk
  tournent au niveau global et ne voient pas la pile arrêtée : ils ne font que poser une action,
  et c'est `TkHit`, appelé dans la pile, qui lit les variables et évalue (`uplevel #k`).
- `TypeDebugDelete` retire la trace si l'interpréteur est détruit trace posée (lecture après
  libération vue par valgrind).

Coût : nul tant que `type debug` est éteint (aucun test sur le chemin des commandes).

**Signatures (v16y).** Deux défauts trouvés en écrivant `exemples/signatures` (`tclTypes.c`,
`TclTypedProcSig`, `TclTypedProcBind`, `BindOption`) :

- une option `{var.T}-o` n'était pas un lien : `isVar` n'était posé que pour les arguments
  positionnels, et l'option recevait une référence de variable (`frame:1:2:0`) comme valeur.
  `isVar` est maintenant posé pour tout champ `var.T` ; la liaison est factorisée dans
  `BindVarArg`, appelée pour un argument comme pour une option ; l'usage écrit `?-o varName?`.
- le défaut calculé d'une option était évalué avant les arguments positionnels, donc ne pouvait
  pas les lire. Une option absente à défaut calculé (`OptDeferred`) est maintenant liée après
  eux ; les options données ou à défaut littéral restent liées d'abord.

Nouveau test `t104_signatures_liens.tcl` ; exemple `exemples/signatures` (comparaison avec les
TIP 288, 457, 460, 479, 480).

**Variadiques n'importe où (v16y).** `tclTypeParse.c` : un nom de champ collé à `}` peut finir par
`...` (`{T}args...`, une écriture qui était une erreur) ; `BuildAssign` valide alors le défaut
comme une liste de `T`. `tclTypes.c` : `TypedArg.group` (mots par répétition : les champs d'un
produit, sinon 1), `TypedArg.vmin` (sans défaut : au moins une) ; `TclTypedSig.vpos`. La locale
perd le `...` (`OptLocalName`) et a le type `list.T`. À l'appel, après les options : les champs
d'avant de gauche à droite (un défaut ne prend un mot que s'il en reste assez), ceux d'après
depuis la fin, le milieu au champ variadique, groupé. À la définition : un seul variadique, pas
de défaut après, pas de `var.T`. L'usage suit les manuels (`vars valeurs ?vars valeurs ...?`).
`{list.T}args` en dernier est inchangé. Test `t105_variadiques.tcl`, exemple
`exemples/signatures/variadiques.tcl`. cproc : `ParseSig` accepte `nom...` ; le champ est une
`list.T` (une `cproc_span_T` en C), la liaison passe par la procédure typée
(`exemples/cproc/variadiques.tcl`).

**`make test` : de 61 échecs à 8 (v16y).** Les 61 échecs ont été triés en faisant tourner la même
suite sur un Tcl 9.0 d'origine (branche core-9-0) et sur la base sans TIP 764 (`stock`) :

| origine | tests | traitement |
|---|---|---|
| environnement (le Tcl d'origine échoue aussi) | 8 `httpProxy` (+ `cmdAH-24.9`, erreur de fichier) | rien |
| TIP 759 (la base) : conversion des résultats de fonction | 6 (`abs`, `min`, `max`, `int`) | `fonctions-conversion.patch` |
| TIP 759 : arbre de `Tcl_ParseExpr` faux pour `( )` | 8 (`parseExpr-14/15/16`) | `parse-expr-tuples.patch` |
| TIP 759 : tuples, `=`, mots nus, `subst -noexpr` | 11 | tests mis à jour |
| TIP 764 : l'accolade mal placée | 2 (`parseOld-10.15/16`) | `annotation-avant-fermant.patch` |
| TIP 764 : `{x}mot` est une annotation ; `bitlen`, `popcount` | 26 | tests mis à jour |

- **`annotation-avant-fermant.patch`** (`tclParse.c`) : pas d'annotation quand le caractère qui suit
  l'accolade est l'un de `] } ) = < > ! & | ^ ? , ; ~ %`. `proc p {} {set w foo}]` redevient une
  erreur au lieu de définir une procédure de corps `]`.
- **`fonctions-conversion.patch`** (`tclCompExpr.c`) : `convert = 0` pour une fonction à la racine
  de l'expression empêchait `INST_TRY_CVT_TO_NUMERIC` : `abs(0x10)` rendait `0x10`, `int(0x10)`
  aussi. Rétabli comme dans Tcl 9.0 ; un tuple ou une valeur typée rendus par une fonction passent
  intacts (la conversion laisse ce qui n'est pas un nombre).
- **`parse-expr-tuples.patch`** (`tclCompExpr.c`, `ConvertTreeToTokens`) : le nœud `NULL_FUNC` que
  TIP 759 place devant une parenthèse ouvrante consommait le `(` et décalait tous les jetons
  (`(1+2)` donnait l'opérateur `2` avec les opérandes `+` et `)`). Il ne produit plus de jeton ;
  un tuple (`LIST`) produit un opérateur `(` avec un opérande par élément. Les parenthèses simples
  redonnent l'arbre de Tcl 9.0.
- **`tests-syntaxe.patch`** (`tests/*.test`, `tclTest.c`) : chaque test modifié porte un commentaire
  `# TIP 759:` ou `# TIP 764:`. Un test qui vérifiait le message « extra characters after
  close-brace » écrit `{x}=mot`, qui le garde ; `testparser` nomme le jeton `annot`. Nouveaux
  tests `parse-5.22` à `5.24` (la règle ci-dessus) et `parseExpr-15.29.1/2` (arbre d'un tuple).

### v16z — `apply` typé (7 novembre 2026)

Patch noyau `apply-type.patch` (après `tests-syntaxe.patch`) : `tclProc.c` seulement. Sources de
types : `tclTypes.c`, `tclTypes.h`, `tclTypesInt.h`, `tclAnnotObj.c`. Nouveau test
`t106_apply_type.tcl`.

Une lambda est une procédure sans nom : `apply {T}{{signature} corps ?ns?} mots...`.

- **`SetLambdaFromAny`** passe la liste d'arguments à `TclTypedProcSig`, comme `proc` ; le nom de
  contexte est `ns::lambda`, pour que les types soient lus dans l'espace de noms de la lambda.
  Une signature typée donne `args` à `TclCreateProc` et sa `TclTypedSig` à `procPtr->typedSig` ;
  la liaison passe ensuite par `InitArgsAndLocals`, comme pour une procédure.
- **`TclNRApplyObjCmd`** : si le mot lambda est annoté, la lambda est son contenu et l'annotation
  est le type de retour (`TclTypedLambdaRet`, qui lit le texte comme `proc {T}nom`, dans
  l'espace de la lambda). Le contrôle du retour est celui des procédures
  (`TclTypedProcReturn`, depuis `codePtr->procPtr`).
- **Cache.** Le littéral `{T}{…}` est compilé en `::tcl::annotraw T contenu`, qui copie le
  contenu : un objet neuf à chaque exécution, donc une Proc reconstruite et un corps recompilé à
  chaque appel (1,5 µs). `TclTypedLambdaFor` garde dans la table des types (`d->lambdas`) une
  lambda par texte `{T}contenu`, vidée au-delà de 512 entrées et à la suppression de
  l'interpréteur. Une valeur qui porte aussi des notes n'est pas mise en cache. Coût : 0,8 µs
  contre 0,5 µs pour la même lambda sans type de retour.
- `type call ?TYPE?` (sources de types seulement, `tclTypes.c` : `TypeCallCmd`, `SigRecord`) :
  l'appel courant comme valeur, lu dans `iPtr->varFramePtr` (une procédure ou une lambda) ;
  `type proc NOM` rend aussi `record`. Test `t107_type_call.tcl`.
- Une note d'instrument (`{@trace}{…}`) n'est pas un type de retour. Une erreur de signature ou de
  type de retour oublie la Proc, pour que l'appel suivant redise l'erreur.

### v16x — l'étiquette d'un retour hors compilation (6 novembre 2026)

Patch noyau `retour-etiquette.patch` (après `execute-lecture-typee.patch`) : `tclBasic.c`
(`TclEvalEx`) et `tclExecute.c` (sortie de `TEBCresume`). Sources de types : `tclAnnotObj.c`,
`tclTypes.h`. Nouveau test `t102_retour_etiquette.tcl`.

Une annotation expire à la fin de la commande qui reçoit le mot (piste B). Dans un corps
compilé, `return {/v}$x` sort du bytecode du corps, et `TclTypedProcReturn` lit l'étiquette avant
l'expiration. Sous `eval`, `uplevel` ou dans un `switch -matchvar`, le `return` est une commande
d'un script non compilé (`TclEvalEx`) ou d'un bytecode imbriqué : l'étiquette expirait avant le
contrôle du retour. `TclAnnotExpireFromRet(interp, mark, code)` remplace l'expiration à ces deux
endroits : sorti par `TCL_RETURN` (niveau 1, code ok) dans une procédure typée
(`iPtr->framePtr->procPtr->typedSig`, la procédure dont on sort, même sous `uplevel 1`), un
résultat étiqueté est d'abord rendu dans le type de retour, puis l'étiquette expire. Le contrôle
du corps voit ensuite une valeur déjà du bon type. Une erreur de type (étiquette qui n'est pas
une variante, retour qui n'est pas une somme) sort avec le même message que dans un corps
compilé. `catch` puis `return -options` garde la valeur typée.

Aussi, pour cproc sous Windows avec tcc 0.9.27 : `type {c!}export` (et le C de cproc) définit,
pour un compilateur qui n'est pas C11 et sans en-tête qui le fournisse, un `_Static_assert` de
secours (un tableau de taille négative) : tcc 0.9.27 ne connaît pas le mot-clé, la glibc le
fournissait sous Linux, pas les en-têtes Windows de tcc (`identifier expected`). Le C de cproc
vérifie aussi que le compilateur produit du code de la taille de ce tclsh (`__SIZEOF_POINTER__`) :
un tcc 32 bits sous un tclsh 64 bits donnait « Bad exe format » au chargement. Test t71 : la
sortie de l'export montre le bloc de secours.

### v16w — sommes balisées, unions (6 novembre 2026)

Pas de patch noyau. Sources de types : `tclTypes.c`, `tclTypes.h`, `tclTypesInt.h`,
`tclTypeParse.c`, `tclAnnotObj.c`, `tclTypePath.c`, `tclTypedVar.c`. `layout/binaliases.tcl` :
`opt(T)` devient `{$T}some, "none"`. Le diagnostic et la décision : `doc/DIAGNOSTIC-SOMMES.md`.

- **Somme `,` : la valeur écrit sa variante.** `TclSumTagged(tp)` (une somme, ni union ni
  `S($champ)`) ; la valeur V est la liste `{nom charge}`, ou le littéral seul. `TclSumDecode`
  (variante et charge depuis V) et `TclSumMake` (V depuis la variante et la charge) sont les deux
  seules portes. `ValidateG` décode et valide la charge dans le type de la variante ; un indice
  de variante n'y fait que contrôler. `TclTypeComplete` avec une variante désignée (étiquette,
  `S/v`) reçoit la **charge** et fait la valeur ; `FillDefaults` complète la charge.
- **Union `|`** : nouveau lexème `UNION` au rang de `,`, `TB_UNION`, `TypeItem.isUnion` ;
  `TclTypesFinishSum(…, isUnion)` ; nom canonique `union<…>` ; `sumMode` vaut
  `TCLT_SUM_TAGGED` ou `TCLT_SUM_UNION` (copié par `CopyInto`). Une union est l'ancienne somme à
  déduction, restreinte aux alternatives disjointes : `UnionOverlap` (sur `TclTypeSumOverlaps`)
  refuse les autres à la définition. Mélanger `,` et `|` au même niveau est refusé.
- **Définitions** : une variante typée d'une somme a un nom ; `{-strict}` et `{-deduce}` sont
  refusés avec un message ; plus d'avertissement sur stderr. `{{double}r}cercle` (un champ seul,
  nommé) est un produit à un champ.
- **Construction** (`tclTypedVar.c`) : `BuildSum` accepte `set {S}v nom charge`, l'étiquette
  (charge conformée puis `TclSumMake`), le chemin `set {S}v(i) 5`, `set {S/v}x …` d'une variante
  produit, l'injection d'une valeur du type d'une variante (erreur si deux variantes ont ce
  type) ; une union accepte plusieurs arguments (la liste). `LabeledElems` : les éléments
  étiquetés d'une liste de sommes (`lappend`, `lset`) deviennent `nom charge`. `TclAnnotSettle`
  : une étiquette sous le type d'une somme vaut aussi sur une valeur typée d'un autre type
  (`return {/const}$d`, `d` une `string`). `{/none}` nomme une variante littérale.
- **Chemins** (`tclTypePath.c`) : `Step`, `SetIn`, `ConstructLevel`, `DerefWalk` décodent et
  refont `nom charge` ; un nom qui n'est pas une variante est un pas dans la charge courante
  (`$f(w)` d'un `forme.rect`), si elle est un conteneur.
- **Vue liste** : une valeur de somme est un conteneur de deux éléments (`lassign $v nom x`), un
  littéral un scalaire (`EffectiveKind`, `AnnotListElemTypeAt`).
- **Casts** : toute valeur se lit en `string` (son texte) ; une union se lit comme le type de
  son alternative ; une somme jamais (message qui donne le chemin `$v(i)`) ; l'injection
  ambiguë est refusée. `TclTypeVariantConvert` travaille sur les charges.
- **Commandes** : `type variant VALEUR`, `type is {union?}S` (au lieu de `{strict?}`) ;
  `type get` nomme la variante littérale d'une somme qui a aussi des variantes typées
  (`opt(rec).none`).
- **Codec C** : `opt` en `some X` / `none` (`BinLinkValue`, `BinFastEnc`, `BinLinkSome`,
  `LinkReprBody`) ; les sommes `S($champ)` (la balise est un champ voisin) gardent la charge
  seule.

Migration : les options des sommes retirées des tests et des exemples ; `inter` (géométrie),
`intersection` et `found` (tcllib) deviennent des unions ; `t94` réécrit (sommes et unions),
`t66` (variantes de même forme) et `t18` adaptés, les sorties des autres tests mises à jour
(valeurs `nom charge`). Reste : l'étiquette `return {/v}…` dans un corps non compilé (`eval`,
`uplevel`, `switch -matchvar`) expire avant le contrôle ; `return [list v …]` marche partout.

### Exemple `zip` (6 novembre 2026, sur v16u)

`exemples/zip/zipmem.tcl` : une archive zip décrite par des types binaires, lue en mémoire,
et `source app.zip` (voir son `LISEZMOI.md`). Une correction dans `layout/filebinary.tcl` :
`::fb::typed` range un `at(N).list(...).T` décodé en tête comme une liste (il le rangeait comme
une valeur seule : `T needs 20 values but got 3`). Constats sur la vitesse de `type binary
decode`, à reprendre : la voie C ne prend qu'un produit en tête (une liste seule passe par la
couche Tcl, 75 fois plus lente) ; décoder à `-offset` dans une grande chaîne coûte sa copie
(11 ms sur 16 Mo, 5 µs dans une tranche) ; un lien non suivi (`-linkdepth 0`) passe par la
couche Tcl ; dans cette couche, un produit anonyme (`prod<...>`) ne se range pas.

### cproc en trois étapes (6 novembre 2026, sur v16u)

`exemples/cproc` : `cproc1_tcl.tcl`, `cproc2_type.tcl`, `cproc.tcl` (voir son `LISEZMOI.md`).
Trois points du modèle relevés en typant `cproc`, à reprendre dans le noyau :

- **Somme vers `string`.** Une valeur d'une somme (même une variante littérale) ne se caste
  pas en `string` (`unknown way to cast the value from ::cproc::kind to string`) ; `{}$v` donne
  son texte. À décider : `string` accepte-t-il toute valeur (son texte) ?
- **`return {/v}[list …]`.** Quand la charge de la variante contient une somme stricte
  (`return {/span}[list $el $en]`, `el` de type `celem.num`), la variante de `$el` est perdue :
  le cast de la charge depuis une liste relit l'élément par son texte. `set {cspan}s $el $en`
  la garde.
- **`switch -regexp -matchvar`.** Son corps n'est pas compilé ; l'étiquette d'un `return
  {/v}…` y expire avant le contrôle du retour (`value "double double" names no variant of the
  strict sum`). Sans `-matchvar` (corps compilé), correct.

La liaison directe de `cproc` lit la représentation d'une valeur annotée (`ptr1` = V, `ptr2` =
T, la chaîne de T est le nom du type) et en fabrique (`Tcl_StoreInternalRep` avec le type
"annotated") : c'est le travail des futures fonctions de stub `Tcl_AnnotatedGetType` /
`Tcl_AnnotatedCreate`, qui devraient le faire sans passer par l'interpréteur.

### v17a — normalisation des nombres, notes gardées par les constructeurs (14 novembre 2026)

Sans patch noyau : seules les sources de types changent (`tclAnnotObj.c`,
`tclTypedVar.c`, `tclTypePath.c`, `tclTypes.h`). Discussion :
`doc/PISTES-any-string.md` §§ 5 et 7 ; sondes `doc/any/` (18 → 25 OK) ; test
t108.

* **Normalisation à la construction.** Un `int` ou un `double` validé prend
  son écriture canonique, comme le fait `expr` (`INST_TRY_CVT_TO_NUMERIC`) :
  `0x10` → `16`, `" 3 "` → `3`, `2e1` → `20.0`, `1` (double) → `1.0`. Dans
  les listes, les valeurs des dicts, les produits, les sommes, élément par
  élément ; à toute construction (`set {T}x`, `type cast`, arguments typés,
  `lappend` sous contrat). Une `string` n'est jamais touchée, ni un
  bitarray, ni les clés d'un dict. Place : `MakeAnnotated`, qui voit toute
  valeur typée naître (`NormContent`) ; vérification sans allocation
  (`snprintf`, `Tcl_PrintDouble`), un objet neuf seulement si le texte
  change. La forme compacte normalisait déjà ; c'est étendu à toute valeur
  typée.
* **Conséquence voulue : un `double` calcule en double.** Avant, `set
  {double}x 5; expr {$x / 2}` rendait **2** (le texte « 5 » se lisait comme
  un entier) ; il rend 2.5. De même `incr` refuse un double, et un double
  ne se lit plus en `int` (`type cast list(2).int` d'un point refusé : t55
  le montre). Les sorties de 22 tests changent par le seul `.0` ; t55 et
  t93 sont adaptés (refus documenté ; `expr` au lieu d'`incr`).
* **tcllib_geometry** : 199 / 210. Les 11 écarts viennent de tcllib, qui
  compare des textes (`{10 10}` contre `{10.0 10.0}`) et dont deux
  résultats (`pointInsidePolygon`, 15.3 et 15.4) reposent sur la division
  entière d'entrées entières ; le code typé déclare ses coordonnées
  `double`, il calcule donc en doubles. À décider : accepter, ou des
  coordonnées `number`.
* **Notes gardées par les constructeurs.** Une note suit la valeur dans une
  liste ou un dict construits (`set {list}P 5 {this}6`, `{list.double}`,
  `{dict.int}`, `{list.any}`) ; un élément noté sans type se lit comme un
  élément du type de la liste, avec ses notes (`lindex`, chemins) :
  `{double vitesse}`. `TclAnnotCarryNotes` (seules les notes voyagent, pas
  une étiquette `{/v}` ni une option `{-x}`) ; `MakeAnnotated` reprend les
  notes d'un contenu seulement noté ; une liste dont un élément est noté
  reste ordinaire (pas de cases : elles ne gardent pas les notes).
* **Coût** : `lappend` d'un double à une `list.double` 0,23 → 0,31 µs ;
  les autres constructions, dans le bruit de la mesure.

### v17b — l'union `{int}i | {double}d` : le nombre de Tcl (14 novembre 2026)

Sans patch noyau (`tclTypes.c`, `tclAnnotObj.c`, `tclTypePath.c`,
`tclTypes.h`). Discussion : `doc/PISTES-any-string.md` § 7 ; test t109.

* **Disjointe sur les formes canoniques.** Depuis v17a, un `int` s'écrit
  `16` et un `double` `16.0` ou `1e+300` : un texte canonique dit lequel il
  est. L'union `{int}i | {double}d` est donc acceptée (`CanonDisjoint`,
  `SumOverlapsEx(tp, 1)` pour les unions) ; `{int}i | {string}s` et
  `{double}d | {string}s` restent refusées, une chaîne pouvant prendre
  l'une ou l'autre écriture.
* **Règle de lecture** : l'alternative la plus stricte, ou celle dans
  laquelle le texte est déjà canonique — ce qui revient à la lecture de
  `expr` : `10`, `-3`, `0x10` → `i` (16) ; `2.0`, `2e1` (20.0), `.5`,
  `Inf` → `d`. Chemin rapide dans la validation (`Tcl_GetNumberFromObj`,
  sans essayer chaque alternative). Un grand entier ou `NaN` passe par le
  chemin général.
* **Normalisation** sans variante connue (élément de `list.num`, champ d'un
  produit, `lappend`) : la variante est tirée du nombre lui-même
  (`NormContent`), donc `{list.num} {1 2.0 0x10 3e0}` → `1 2.0 16 3.0`.
* **Lecture rapide.** Une boucle rend les éléments nus (`BareLoopElem` :
  scalaire simple, ou union int|double) ; `$P(x)` dans `expr` lit le nombre
  d'un champ union sans enveloppe (`TclTypedFieldNumber`, par
  `NumUnionFieldIndex`, sans cache : `SimpleFieldIndex` garde son sens pour
  les autres lectures). `lindex` rend l'élément typé (`num.i`, `num.d`).
* **tcllib_geometry en `num`** : `type def num {{int}i | {double}d}`, `type
  alias coord num`, `point {{coord}x; {coord}y}`, `polyline list.coord`.
  **210 / 210** (contre 199 en `double` : tcllib compte sur la division
  entière d'entrées entières et compare des textes). Les variantes C (`-c`,
  `-cproc`) gardent `coord` = `double`, leurs structures étant des doubles.
* **Coût** (µs par appel, `double` → `num`) : `distance` 1,6 → 1,8 ;
  `areaPolygon` (100 nombres) 13 → 14-15 ; `pointInsidePolygon` 15 → 22
  (54 avant la lecture rapide des champs ; le reste : le cast des arguments
  nus vers l'union).

### v17c — `type canonic` et `type parse` (14 novembre 2026)

Sans patch noyau (`tclTypes.c`, `tclAnnotObj.c`, `tclTypes.h`). Décidé le
3 novembre (`doc/PISTES-annotations-locales.md`) et le 13
(`doc/PISTES-any-string.md` § 7) ; référence : ANNOTATIONS § 6.3b ; test
t110 ; sondes `doc/any/` 32 OK sur 43.

* **`type canonic ?-notes? V`** : `{T}contenu`. `T` est le texte du type
  (`TypeTextObj`, celui de `type def` : le nom d'un type nommé, qualifié
  pour un type d'espace, `list.num`, un produit anonyme en entier), sans la
  variante. Le contenu est reconstruit selon le type (`CanonContent` :
  listes, dicts — clés telles quelles, dans leur ordre —, produits, sommes
  étiquetées, unions par la variante lue ; scalaires normalisés, même un
  élément seulement noté), puis mis en forme d'un élément de liste
  (`{string}{}`, `{string}{a b}`). Les cases (`{-compact}`) s'écrivent déjà
  canoniques : lues sans conversion.
* **Notes** : un ensemble (piste B) — triées, sans doublon, séparées par des
  virgules : `{double@alpha,zeta}5.0`. Dans une note, tout caractère ASCII
  hors lettres, chiffres, `_`, `.` s'écrit `%XX` (le point reste : il dit
  l'imbrication). Une valeur seulement notée : `{@vitesse}5` ; une valeur
  nue : refus (elle n'a rien à garder ; les méta-types, étape 5, diront sa
  forme). `-notes` : `T@notes` sans contenu. `TclAnnotNoteList` donne les
  notes vues d'un lecteur (comme `note get`).
* **`type parse TEXTE`** : `{T}contenu`, `{T@notes}contenu`,
  `{@notes}contenu`. Le type est lu par `TclTypeParse` (inconnu : refus),
  le contenu posé par le chemin de `type cast` (refus s'il n'y entre pas),
  puis les notes, décodées, empilées et réglées. Le texte doit être une
  annotation suivie d'un seul élément de liste.
* **Lois vérifiées** : `type parse [type canonic $v]` ≡ `$v` (type, notes,
  texte) pour les scalaires, grands entiers, chaînes vides, nominaux,
  listes imbriquées, dicts, produits nommés et anonymes, types d'espace,
  sommes, littéraux, unions, liens `var.T`, bitarrays ; `type canonic`
  d'un texte canonique relu le rend tel quel.
* **Pas gardé** : les notes des éléments d'un conteneur (la forme
  `{T@notes}` imbriquée est l'étape 6), les types des éléments d'une
  `list.any` (son sens change avec les méta-types, étape 5), l'option
  `{-compact}` (une représentation, pas une valeur). Une note dont le texte
  est devenu un nom de type serait relue comme un type.

### v17d — un seul ordre de résolution (15 novembre 2026)

Sans patch noyau (`tclTypes.c`, `tclTypedVar.c`, `tclAnnotObj.c`,
`tclTypes.h`). `doc/PISTES-any-string.md` § 6, corrigé le 15 novembre :
**les conversions restent explicites, procédures comprises**. Référence :
ANNOTATIONS § 5.6 ; test t111 ; sondes 38 OK sur 43.

* **Valeur typée** (set, contrat, argument) : le même type,
  l'élargissement (`TclTypeEnters` : `int` → `double`, nominal → base), la
  variante d'une somme qui a exactement son type. Rien d'autre :
  `TclTypeCastImplicit` (le cast, `implicit` = 1) rend `TCL_CONTINUE`
  avant les règles et les conversions intégrées, et l'appelant dit
  « type mismatch ... (use an explicit cast) ».
* **Arguments** : un argument typé n'est plus un cast. `proc VeutEntier
  {{int}i}` refuse un double (il tronquait), une `{string}`, un `double`
  pour `{Celsius}`, un `mm` pour `{m}`. Le cast s'écrit à l'appel :
  `VeutEntier {int}$d` (l'annotation de l'appel est réglée d'abord,
  `DeclareTypedTp`). Une somme garde son message (« lire sa valeur par son
  chemin »). `string` et `any` lisent toujours tout.
* **type cast** : la variante d'une somme passe avant les règles
  (`S2 = {Celsius}c, {string}s` et une règle `Celsius → S2` : `{Celsius}10`
  donne `c 10.0`, comme set).
* **Valeur nue** (ou seulement notée) : `TclTypeCompleteBare`, partout
  (`set`, `type cast`, `{T}$x`, arguments, contrats, sommes de `set`) :
  - un nominal avec une règle depuis son sous-jacent (`type convert string
    Jour`, `type convert double Pos`) : lecture du sous-jacent, la règle,
    lecture de T — la validation du nominal (`Jour` nu `10/11` refusé ; le
    chemin rapide des nombres d'une procédure typée la consulte aussi) ;
  - sinon la lecture native ; si elle échoue, une règle `any T`, puis
    `string T` (toute valeur se lit en chaîne) : `set {tson}T $texte`,
    `set {Pt}p (1,2)`.
  La règle reçoit une copie ; une règle qui relit une valeur nue du même
  type n'est pas rappelée (pile `bareRuleStack`, 16 niveaux).
* **`set {T}v $x`**, un seul argument pour un produit de plusieurs champs :
  la valeur entière (lecture native, règle), comme `type cast` (c'était
  « wrong # args »).
* **Nominal de collection** (`type def polygone list.point`) : `set
  {polygone}P $L`, `L` une `list.point` typée, ne déplie plus `L` en
  éléments (`BuildList`, `BuildDict` pour un nominal de dict) : base →
  nominal, refusé comme en argument ; `{polygone}$L` l'écrit. Un nominal
  vers sa base, ou deux valeurs du même nominal, se déplient toujours.
* Sorties mises à jour : t89 (message), t94 (une énumération vers
  `{string}` passe toujours ; une somme vers `{int}` garde son message),
  `cproc/liaison` (`list.point` vers `{polygone}` : refusé, les deux
  liaisons d'accord), `attentrel/achat` (message), t59 (le refus d'un
  nominal vers un autre arrive plus tôt, avec « type mismatch »).

### v17e — les méta-types (15 novembre 2026)

Sans patch noyau (`tclTypes.c`, `tclAnnotObj.c`, `tclTypedVar.c`,
`tclTypes.h`). `doc/PISTES-any-string.md` §§ 2–5 ; référence : ANNOTATIONS
§ 2.6 ; test t112 ; sondes 42 OK sur 43 (le reste : `{T@notes}`, étape 6).

* **`TclMeta`** (`tclTypes.h`) : `TCL_META_BARE`, `_TYPED`, `_NOTED`,
  `_TYPED_NOTED`, des bits (`TCL_META_ANY` = 15). `TclAnnotMeta(v)` : un
  texte brut non résolu (`list {int}5`, `{this}6`) est une note ; une
  étiquette `{/v}` ou une option `{-x}` ne compte pas.
* **Types** `bare`, `typed`, `noted`, `typednoted` intégrés (noms réservés),
  `any` = 15 (`TclType.metaMask`). `TclTypeMetaMask` : le masque d'un
  méta-type, ou d'une union de méta-types (`type def annotee {noted |
  typednoted}` ; disjoints par leurs masques, `CanonDisjoint`).
  `TclTypeIsAny` = « un masque » : tous les chemins qui gardaient une
  valeur telle quelle sous `any` le font sous un méta-type.
* **Une exigence, pas une conversion** : `TclTypeMetaCheck` (« expected a
  typed value but got a bare value "5" »). Aux entrées : le réglage d'une
  pile (`{typed}$x`, `type cast`, `proc f {{bare}x}` : les méta-types
  sortent de la pile des types, l'état du résultat est vérifié à la fin),
  `TypeCastEx` (l'identité), `DeclareTypedTp` (procédures typées),
  `TclTypedConformHint` (champs, valeurs de dict), `BuildList`
  (`list.typed`), `set {typed}v $x` (la valeur telle quelle, **sans
  contrat** : vérifiée à cet endroit seulement).
* **`any` devient l'identité** : `type cast any $g` garde `int` et la note
  (c'était `any mm`) ; `{any}a` en argument aussi ; un élément nu d'une
  `list.any` reste nu à la lecture (il devenait `any`) ; `dict.any` garde
  le type de ses valeurs (il le perdait). À la lecture, un élément sous
  `any` ou un méta-type n'est plus enveloppé (`WrapElem`, `TypeNotesOnly`).
* **`type meta V`** : la variante d'une énumération `"bare", "typed",
  "noted", "typednoted"` (`type variant` la lit), notée du type résolu
  (`TypeTextObj`) ou, pour une valeur nue, du nom de son `Tcl_ObjType`
  (`int`, `list`, `dict`, `cmdName`… ; rien pour une chaîne pure). La note
  est posée **expirée** (`TclAnnotAddNote`, sous une marque, v16m) : une
  métadonnée, jamais résolue — sans quoi `set m [type meta $i]` lirait la
  note `int` comme un cast.
* **`type canonic`** d'une valeur nue : `{bare}texte` (`-notes` : `bare`) ;
  `type parse {bare}5` la relit nue (décidé le 14 : attendre l'étape 5).

### v17f — `{T@notes}` dans un constructeur (15 novembre 2026)

Sans patch noyau (`tclAnnotObj.c`, `tclTypes.c`). Test t113 ; sondes
43 OK sur 43.

* `AtSplit` : le `@` du premier niveau d'une annotation (hors littéral
  `"…"` ; à la position 0, `{@step}` reste une note d'instrument, v16y).
  `ClassifyAnnotRaw` classe `{T@notes}` comme T (T inconnu : `ANN_BAD`,
  « unknown type "intt" »). Le réglage (`TclAnnotSettle`) lit les notes
  (`AtNotes` : virgules, `%XX`, le point gardé) et les pose au fond de la
  pile restante ; le contrôle de la compilation de `set x {…}mot` ne la
  prend plus pour une annotation locale.
* `{int@}5` vaut `{int}5`. Pas sur un nom de variable (`set {int@a}v` :
  un nom prend un type) ; `type cast` prend toujours un type seul.
* `type canonic` règle le mot reçu (`type canonic {double@v}5` →
  `{double@v}5.0`) ; `type meta` le voit tel qu'il arrive.

### v17g — `list(LO:HI).T` (15 novembre 2026)

Sans patch noyau (`tclTypeParse.c`, `tclTypes.c`, `tclTypesInt.h`,
`tclTypes.h`, `tclAnnotObj.c`, `tclTypePath.c`, `tclTypedVar.c`). Test
t114. Le besoin : la cardinalité `1..n` de VolɷDuctus (CONCEPTION § 2).

* Syntaxe décidée le 15 novembre : le « : » des intervalles de chemin
  (`$L(1:3)`), `Inf` pour « sans borne » ; `end` refusé avec un message (il
  nomme le dernier élément d'une liste qui existe). `ParseListRange` ne
  coupe que sur un « : » seul (`list(::ns::u16).T` reste un préfixe
  binaire).
* `TclType` : `lenRange`, `lenMin`, `lenMax` (-1 : Inf) ; une telle liste
  reste extensible (`arity` = -1 : disposition, `lappend`, conversions).
  `TclTypesMakeListRange` (interné `list(1:Inf)<int>`) ; `list(N:N)` →
  `list(N)`, `list(0:Inf)` → `list.T`.
* `TclTypeListLenCheck` remplace les contrôles d'arité de la validation
  (forme ordinaire et cases) ; un chemin qui ajoute au-delà de `HI` est
  refusé ; le `lappend` sur place sous contrat n'est pris que sans borne
  haute. `ArityWithin` (inclusion), `TclTypeSame`, `DefText` (`type
  canonic` écrit `list(2:5).int`), `DerefTypeG` en tiennent compte.

### v17h — `note get` : un ensemble, joint par des virgules (15 novembre 2026)

Sans patch noyau (`tclAnnotObj.c`). Décidé le 14 : rénover `note get`
une fois la réforme des notes achevée.

* `NotesJoined` (`note get`, l'affichage `type@notes` de `type get`) : les
  notes triées, sans doublon, jointes par « , » — comme `type canonic` et
  `{T@notes}`, le point restant dans une note (l'imbrication). Les notes
  telles quelles, sans l'encodage `%XX`. `{mm}{px}5` : `mm,px` (c'était
  `mm.px`, de la plus ancienne à la plus récente) ; `list<int>@hello,mm`.
* `note has` et `note delete` ne changent pas.
* Sorties mises à jour : t48, t49, t113. ANNOTATIONS (les sept langues) :
  exemples et légende de l'affichage.

### v17i — `T(chemin)`, le type d'une partie (15 novembre 2026)

Sans patch noyau (`tclTypeParse.c`). Test t115 ; ANNOTATIONS § 7.4.
Proposé le 15 novembre (VolɷDuctus : une instance est une valeur dont le
type est le produit de ses blocs ; l'analogie list ↔ tableau, dict ↔
struct, celle de l'arbre de ParseExpr écrit en Tcl).

* `TypePathOf` : un NOM(…) dont le type est un produit, ou une liste, un
  dict nommés (pas `list`, `dict` eux-mêmes : `list(4)` garde son sens),
  se lit comme un chemin. Chaque pas : un champ (produit), un indice,
  `end` ou `*` (liste : le type des éléments), une clé (dict ; un dict à
  clés fixées vérifie la clé), une variante (somme, dans le chemin).
  Les types nominaux scalaires sont traversés jusqu'à leur structure.
* Une somme en tête garde `S(v)` (la variante choisie) et `S($champ)`.
  Pas de conflit avec les familles : elles sont cherchées avant.

## v17j — méthodes TclOO typées (20 novembre 2026)

Les méthodes TclOO acceptent désormais les signatures typées des procédures :
`method ajouter {{int}n} {…}`, `constructor {{string}nom; {int}stock} {…}`,
`method {double}moitié {{int}n} {…}` (type de retour), `oo::objdefine o method …`.

### Le correctif (`oo-methodes-typees.patch`, sur `generic/`, `patch -p1`)

* `tclOOMethod.c` : `MethodSig`, appelé par `TclOONewProcMethod` et
  `TclOONewProcInstanceMethod` à la place de `TclListObjLength`, lit la
  signature comme `proc` le fait (`TclTypedProcSig`). Une liste typée (un
  produit) fait créer la méthode avec `args`, et la signature est posée sur la
  Proc (`procPtr->typedSig`) : la liaison des champs à l'appel et le contrôle
  du type de retour passent par le code des procédures (`InitArgsAndLocals`,
  `TclTypedProcReturn`), que les méthodes empruntent déjà. Une liste classique
  est vérifiée comme avant.
  Les appelants peuvent passer des objets sans propriétaire (refCount 0 : les
  méthodes des propriétés, `Tcl_ObjPrintf`) : `MethodSig` lit des copies, sans
  jamais prendre ni lâcher leur dernière référence.
* `tclOOInfo.c` : `MethodArgs` remplace les trois boucles de
  `info class definition`, `info class constructor`, `info object definition` :
  une signature typée rend ses noms et ses défauts (`{n {m 5}}`), comme
  `info args` / `info default` pour une procédure.

### Vérifié

* `t116_methodes_typees.tcl` / `.out` (format de `tests_tclsh`) ;
* `oo*.test`, `proc*.test`, `apply.test` : 710 tests, 0 échec (dont les
  propriétés, `ooProp.test`, cassées par une première version qui lâchait la
  dernière référence du nom de méthode) ;
* la suite complète : 51095 tests, 8 échecs, tous dans `httpProxy.test`
  (le réseau du bac à sable) ;
* les 78 tests de `tests_tclsh` : identiques à leurs `.out`.

### Ce qui reste

`variable {int}n` dans `oo::define` : l'annotation est acceptée et ignorée
(la variable s'appelle `n`, sans type). On type aujourd'hui dans le
constructeur (`set {int}n 0`), et le type reste ensuite. Un `variable` typé
demanderait de garder le type dans la déclaration de classe et de l'appliquer
à la création de chaque objet.

## v17k — un seul point d'entrée pour créer une procédure (20 novembre 2026)

Jusqu'en v17j, le typage des signatures (v16p) était branché dans `Tcl_ProcObjCmd`, juste
avant `TclCreateProc` : seuls les créateurs qui recopiaient ce bloc l'avaient (`apply`,
v16z ; TclOO, v17j, `MethodSig`). Trois copies du même code.

### Le correctif (`procs-typees-createurs.patch`, après `oo-methodes-typees.patch`)

* `tclProc.c` : `TclCreateTypedProc(interp, nsPtr, nameObj, procName, argsObj, bodyObj,
  &procPtr)` lit la signature (`TclTypedProcSigNs`), met `args` à la place d'une liste
  typée, appelle `TclCreateProc` et pose `procPtr->typedSig`. Une liste classique passe
  par `TclCreateProc` comme avant. `nameObj` porte le type de retour (`{T}nom`) ;
  `nsPtr` est l'espace des types (NULL : celui du nom, qualifié depuis l'espace courant).
  Les objets de l'appelant peuvent être sans propriétaire (refCount 0) : lus en copie,
  jamais libérés. Pas d'errorInfo : chaque appelant ajoute le sien.
  `proc` et `apply` l'appellent à la place de leurs blocs.
* `tclOOMethod.c` : `MethodSig` disparaît, `TclOONewProcMethod` /
  `TclOONewProcInstanceMethod` reviennent au code d'origine, sans le contrôle préalable de
  liste (une signature typée n'est pas une liste ; une liste mal formée donne l'erreur de
  `proc`). Ce sont les quatre fonctions qui appellent `TclCreateProc`
  (`TclOOMakeProcMethod{,2}`, `TclOOMakeProcInstanceMethod{,2}`, exportées par les stubs
  internes de TclOO) qui passent par `TclCreateTypedProc` : une extension qui crée ses
  méthodes par elles en hérite.
* Sources de types : `TclTypedProcSigNs` (l'espace donné par l'appelant), déclarations
  dans `tclTypes.h`.

### Deux défauts de la v17j corrigés

* **Copie d'objet** (`oo::copy`) : `CloneProcedureMethod` refait la liste d'arguments
  depuis les locales compilées, qui ne contiennent que `args` ; la copie perdait la
  signature (`$c seul x` accepté, `x` non lié). La signature est désormais partagée
  (`TclTypedSigRetain`).
* **Espace des types** : la v17j lisait les types dans l'espace courant, `::oo::define`
  pendant une définition (`method nx {{point}p}` dans `namespace eval geom` : « unknown
  type »). Comme pour une procédure (l'espace de son nom), les types d'une méthode se
  lisent dans l'espace qui contient la commande de sa classe (de l'objet, pour
  `oo::objdefine`) ; un objet anonyme (`::oo::ObjN`) prend celui de sa classe ; à défaut,
  l'espace global.

### Vérifié

* t116 complété (copie, espace de la classe, objet anonyme, erreur de liste identique à
  `proc`) ; les 78 tests de `tests_tclsh` ;
* `oo*.test`, `proc*.test`, `apply.test`, `info.test`, `namespace.test` : 1311 tests,
  0 échec.

## v18a — membres-barre.patch : `{/nom}` et `S/v` (27 novembre 2026)

`membres-barre.patch` (à appliquer en dernier, voir `ORDRE.txt`) :

* `tclCompExpr.c` : l'opérande de droite de `is` lit des noms, `.`, `/membre` et des groupes
  entre parenthèses alternés (`x is temp/celsius`, `x is opt(int)/some`,
  `x is list(2).int`, qui s'arrêtait avant à la première parenthèse fermante) ;
* `tclCompCmdsSZ.c` : `set {S}v {/i}5` compilé reconnaît l'étiquette à sa barre initiale
  (avant : au « : » final).

Le reste (étiquettes, `X/m`, messages) est dans les fichiers du prototype ; voir `REPRISE.md`.

## notes-substitution.patch (v18j)

`TclSubstTokens` (évaluation directe) : pour un mot annoté dont le suffixe est littéral,
`{style.couleur=$c}5`, le texte de l'annotation passe par `TclAnnotSubstText` avant
`TclNewRawAnnotation`. Comme le texte d'`expr`, celui d'une annotation est littéral pour le
parseur (le jeton `TCL_TOKEN_ANNOT` ne change pas, il n'a toujours pas de composants) ; c'est la
machinerie des annotations (tclAnnotObj.c) qui substitue les valeurs de notes `=$nom`,
`=${nom}` et `=[script]`, une fois, quand le mot est évalué, dans la portée de celui qui l'a
écrit. Le chemin compilé (`::tcl::annotraw`, `::tcl::annotate`) et le suffixe non littéral
passent par tclAnnotObj.c, sans patch.


## annot-conversions.patch (v18k)

Une conversion du noyau ne remplace plus la représentation d'une valeur annotée (elle y perdait
son type et ses notes ; la chaîne restait). Chaque lecteur travaille sur le contenu
(`TCL_ANNOT_CONV`, `TCL_ANNOT_UNWRAP`), où la représentation est mise en cache, la valeur
annotée restant intacte : `TclGetWideBitsFromObj` (`binary format i/w`, `wide()`),
`TclNarrowToBytes` (`binary format a*`), `Tcl_GetRegExpFromObj` (`regexp`, `regsub`,
`switch -regexp`, `lsearch -regexp`), `TclCompileObj` et `CompileExprObj` (un script ou une
expression), `Tcl_GetCommandFromObj` (un nom de commande), `Tcl_GetIndexFromObjStruct` (une
option, `after info` ; `objPtr` peut être NULL), la sous-commande d'un ensemble
(`tclEnsemble.c`), `TclGetChannelFromObj`, `Tcl_GetEncodingFromObj`, `GetNamespaceFromObj`, les
formats de `clock`. Trouvés par le détecteur `::tcl::unsupported::annotlost` (tclAnnotObj.c).
Corrigé en route, un bogue de Tcl 9 : `lsort` testait `getElementsProc` sur `objv[1]` (la
première option) au lieu de la liste ; avec une option annotée, l'appel visait NULL.

## collections-typees.patch (v18k)

Ce qui sort d'une collection typée garde son type. `lsort` (hors `-indices`) et
`lsearch -all -inline` rendent la collection typée (`TclAnnotCollLike`), `lsearch -inline`
l'élément typé (`TclAnnotElemLike`) ; `dict get` et `dict for` (`Tcl_DictObjGet`,
`Tcl_DictObjFirst`) typent la valeur sur place dans le contenu privé du dict (la chaîne ne
change pas), comme les éléments d'une `list.T` ; `dict values` rend une `list.T`,
`dict filter` un `dict.T`. `lrange` et `lreverse` passent par tclAnnotObj.c, sans patch.

## expr-profil.patch (v18l)

`expr` diagnostique sa vectorisabilité : `TclExprProfile` (tclCompExpr.c) reprend l'arbre que
`ParseExpr` construit pour compiler, et le parcourt dans l'ordre d'évaluation (celui où
`CompileExprTree` consomme littéraux, fonctions et jetons). Il rend un profil : pur ou la
raison du refus (le sous-ensemble que l'évaluateur de `type map` compile en nombres bruts),
variables lues et écrites, et parmi les écrites les accumulateurs (lus avant d'être écrits),
les temporaires, les cumuls additifs (`s = $s + E`, `s` lu nulle part ailleurs), les écritures
conditionnelles (sous `?:`, `&&`, `||`). Commande de diagnostic :
`::tcl::unsupported::exprprofile EXPR` (enregistrée par tclTypes.c). Étape 1 : le profil n'est
pas encore utilisé par la compilation des boucles. La liste des fonctions vient de `type map`
(`TclMapFuncKnown`), une seule source.


## Découpage des sources (5 décembre 2026)

Les notes quittent `tclAnnotObj.c` pour `tclAnnotNotes.c` ; ce qui traverse les deux
fichiers est déclaré dans `tclAnnotInt.h` (interne). Construction : dans `ORDRE.txt`,
`decoupage-annotations.patch` (`unix/Makefile.in`) et `decoupage-annotations-win.patch`
(`win/Makefile.in`, MinGW ; suppose `windows-mingw.patch` appliqué) ; `make` relance
`config.status` de lui-même. Pour MSVC seulement, à la main :
`patch --binary -p1 < noyau/decoupage-annotations-vc.patch` (`win/makefile.vc`).
`maj.sh` copie les nouveaux fichiers, et se relance quand l'archive en apporte une
nouvelle version (la liste des fichiers et des patchs est alors la sienne).

Deuxième étape (5 décembre, soir) : les cases quittent `tclAnnotObj.c` pour `tclCompact.c`.
`decoupage-cases.patch` et `decoupage-cases-win.patch` (dans `ORDRE.txt`). Pour MSVC,
ajouter à la main dans `win/makefile.vc`, sous la ligne `$(TMP_DIR)\tclAnnotNotes.obj \` :

	$(TMP_DIR)\tclTypeCompact.obj \

Le fichier s'appelle ensuite `tclTypeCompact.c` (demande de l'utilisateur) :
`renommage-tclTypeCompact.patch` (dans `ORDRE.txt`). `generic/tclCompact.c` n'est plus
utilisé : `fossil rm generic/tclCompact.c` s'il a été commité.

Troisième étape (5 décembre, soir) : `tclTypeCollections.c` (le `typeref`, la vue liste des
valeurs annotées et leurs éléments typés, la fabrication et la normalisation des valeurs
typées, les étiquettes) et `tclTypeRegisterOps.c` (les spécialisations intégrées) quittent
`tclAnnotObj.c`. `decoupage-collections.patch` et `decoupage-collections-win.patch` (dans
`ORDRE.txt`). Pour MSVC, ajouter à la main dans `win/makefile.vc`, sous la ligne
`$(TMP_DIR)\tclTypeCompact.obj \` :

	$(TMP_DIR)\tclTypeCollections.obj \
	$(TMP_DIR)\tclTypeRegisterOps.obj \

Quatrième étape (5 décembre, soir) : `tclTypes.c` se découpe en `tclTypeBinary.c`,
`tclTypeProc.c`, `tclTypeMap.c`, `tclTypeVectorize.c`, `tclTypeStraight.c`,
`tclTypeExprTree.c` ; `tclTypesLocal.h` (interne) déclare ce qui les traverse.
`decoupage-types.patch` et `decoupage-types-win.patch` (dans `ORDRE.txt`). Pour MSVC,
ajouter à la main dans `win/makefile.vc`, sous la ligne `$(TMP_DIR)\tclTypeRegisterOps.obj \` :

	$(TMP_DIR)\tclTypeBinary.obj \
	$(TMP_DIR)\tclTypeProc.obj \
	$(TMP_DIR)\tclTypeMap.obj \
	$(TMP_DIR)\tclTypeVectorize.obj \
	$(TMP_DIR)\tclTypeStraight.obj \
	$(TMP_DIR)\tclTypeExprTree.obj \

Cinquième étape (5 décembre, soir) : le reste de `tclTypes.c` se répartit par notion :
`tclTypeAlgebraic.c` (sommes et produits), `tclTypeFamily.c` (cast, conversions, règles de
famille), `tclTypeCmd.c` (la commande `type`), `tclTypeCompile.c` (`is`, `declare`,
déclarations compilées, tuples). `decoupage-types-tronc.patch` et
`decoupage-types-tronc-win.patch` (dans `ORDRE.txt`). Pour MSVC, sous la ligne
`$(TMP_DIR)\tclTypeExprTree.obj \` :

	$(TMP_DIR)\tclTypeAlgebraic.obj \
	$(TMP_DIR)\tclTypeFamily.obj \
	$(TMP_DIR)\tclTypeCmd.obj \
	$(TMP_DIR)\tclTypeCompile.obj \

Sixième étape (5 décembre, soir) : l'entrée des bibliothèques externes
(`TclTypesRegisterOps`, `Ext*`) passe de `tclTypeFamily.c` à `tclTypeRegisterOps.c`.
`decoupage-registerops.patch` (dépendance de `tclTypeRegisterOps.o` sur `tclTypesLocal.h`,
`unix/Makefile.in` seulement). Rien à faire pour Windows ni MSVC.

Enveloppes transparentes (6 décembre) : `enveloppe-v3.patch` (dans `ORDRE.txt`) ajoute la
version 3 de `Tcl_ObjType` (`contentProc`, `setContentProc`) dans `tcl.h`, et la descente
générique dans `tclObj.c` et `tclDictObj.c`. `tcl.h` change : **tout** se recompile
(`maj.sh` fait `make clean`). Les extensions compilées contre l'ancien `tcl.h` restent
compatibles (leurs types sont plus courts : sans enveloppe).

API des annotations (6 décembre) : `testannotation.patch` (dans `ORDRE.txt`) ajoute la
commande de test `testannotation` à `tclTest.c` et `tests/annotation.test`. Lancer :
`make tcltest` puis `make test TESTFLAGS="-file annotation.test"`. L'API elle-même est
dans `tclAnnot.h` et `tclAnnotNotes.c` (copiés par `maj.sh`).

Le setter des enveloppes (6 décembre) : `enveloppe-setcontent.patch` (dans `ORDRE.txt`).
`tclObj.c` : `TclEnvelopeSetContent` (remplace le contenu d'une enveloppe non partagée par
son `setContentProc` ; l'enveloppe garde sa forme ou refuse). `tclExecute.c` : `incr` sur
une enveloppe passe par la descente générique (`TCL_ENVELOPE_P`), le résultat reste un
calcul (valeur ordinaire). `tclTest.c` : `testannotation setvalue` ; `tclTestObj.c` : les
deux champs V3 du type de test V1 (avertissement `-Wmissing-field-initializers`) ;
`tests/annotation.test` : 7 tests de plus (30). Rien à faire pour Windows ni MSVC.

Le script structuré (10 décembre) : `script-structure.patch` (dans `ORDRE.txt`).
`tclBasic.c` : en tête de `TclNREvalObjEx`, une valeur typée `script` (types intégrés
`command` et `script`) est évaluée commande par commande par `TclTypedEvalScript`
(`tclTypeProc.c`, copié par `maj.sh`), sans passer par sa chaîne. Rien à faire pour
Windows ni MSVC. Test : `tests_tclsh/t172_script_structure.tcl`.

L'enveloppe de mot (10 décembre, prototype, TIP 1 § 3.8) : `enveloppe-mot.patch` (dans
`ORDRE.txt`). Une préposition écrite (`{~}`, `{-v}`) ou un adverbe (sur le premier mot)
devient une enveloppe de mot (`tclWordObjType`, dans `tclAnnotObj.c`, copié par `maj.sh`).
Dans le cœur :
* `tclExecute.c` : une substitution livre le contenu — chargements de variables, retour
  d'appel (sauf le mot que `::tcl::annotate` vient de rendre), `lindex` compilé ;
* `tclParse.c` : la même règle pour `TclSubstTokens` ; « `^` » permis après `{X}` (`{~}^a`) ;
* `tclBasic.c` (`EvalObjvCore`) : résolution du nom sur le contenu du premier mot ; la
  rection du verbe vérifiée avant l'appel, seulement s'il existe des enveloppes de mot ;
* `tclCompile.c` : une commande dont un mot porte une préposition n'est pas compilée en
  ligne (sauf `set`) ; `tclCompCmdsSZ.c` : `set x {~}v` passe à l'exécution ;
* `tclVar.c` : `set x {~}v` range le contenu ;
* `tclCmdIL.c` : `lsearch` lit `{~}`, `{eq}`, `{==}` ; `tclIOCmd.c` : `{-nonewline}puts`.
Rien à faire pour Windows ni MSVC. Test : `tests_tclsh/t173_enveloppe_mot.tcl`.

Le modèle complet de l'enveloppe de mot (10 décembre) : `mot-complet.patch` (dans
`ORDRE.txt`). Toutes les têtes simples d'un mot écrit font une enveloppe de mot ; rien
n'expire plus, sauf l'étiquette `{/nom}`.
* `tclParse.c` : `TclSubstTokens` passe par `TclAnnotateWord` (`tclAnnotObj.c`) ;
* `tclVar.c` : `set x {zz}5` refuse une tête qu'il ne régit pas (« write {{}zz} for a
  note ») ; inclut `tclAnnotInt.h`.
Rien à faire pour Windows ni MSVC.

L'étiquette de somme en enveloppe de mot (10 décembre) : `etiquette-mot.patch` (dans
`ORDRE.txt`). `tclVar.c` : `set` ne retire pas une étiquette `{/v}` (elle est pour le
contrat d'un `set` typé), ne la prend pas pour une note, et ne range le contenu nu que
pour un nom sans type. Rien à faire pour Windows ni MSVC.

Plus d'expiration différée (10 décembre) : `sans-expiration.patch` (dans `ORDRE.txt`).
* `tclCompile.h`, `tclCompile.c` : les instructions `annotMark`, `annotExpire` sont
  retirées (et leur émission autour d'une commande à mot annoté) ;
* `tclExecute.c` : leur exécution, et la marque du bytecode (`TD->annotMark`) ; à la fin
  d'un bytecode imbriqué, seul `TclAnnotReturnLabel` reste (un `return {/v}$x` sous
  `eval` dans une procédure typée) ;
* `tclBasic.c` : la marque de `TclEvalEx`, même chose.
Les commandes `::tcl::annotmark` et `::tcl::annotexpire` disparaissent (`tclAnnotObj.c`).
Rien à faire pour Windows ni MSVC.

Le parseur réorganisé (11 décembre) : `parse-prefixes.patch` (dans `ORDRE.txt`).
`tclParse.c` : la boucle des mots de `Tcl_ParseCommand` passe de 454 à 251 lignes ; trois
fonctions statiques en sortent :
* `ParsePrefixKind` : les accolades lues forment-elles un préfixe (`{*}` → `PREFIX_EXPAND`,
  `{X}` → `PREFIX_ANNOT`) ; la place des préfixes génériques à venir de la TIP 1 ;
* `ExpandWord` : la fin d'un mot `{*}` (le bloc d'origine de Tcl, déplacé tel quel) ;
* `AnnotParenWordLength` : le mot `{T}nom(a, b)`.
Comportement identique : jetons comparés à l'octet sur 388 843 lignes (tests du cœur,
tests_tclsh, library, exemples) et sur des cas limites (`outils/jetons_parseur.tcl`,
`outils/jetons_cas_limites.tcl`). Rien à faire pour Windows ni MSVC.

L'annotation substituée `"…"mot` (11 décembre, TIP 1 § 3.7) : `annot-guillemets.patch`
(dans `ORDRE.txt`, après `parse-prefixes`).
* `tclParse.c` : `PrefixFollows` (le test « une valeur suit sans blanc », sorti de
  `ParsePrefixKind`) ; `QuotedPrefix` : après `"…"`, si une valeur suit, insère un jeton
  `TCL_TOKEN_ANNOT` devant les jetons de la chaîne, `numComponents` = leur nombre ;
  `TclSubstTokens` substitue la tête avant le mot.
* `tclCompile.c` : `TclCompileTokens` pousse la tête substituée (au lieu du littéral) et
  appelle `::tcl::annotate`.
* `tclCompCmds.c`, `tclCompCmdsSZ.c` : `foreach`, `lmap`, `dict for` et `set` ne compilent
  en ligne que les têtes littérales (`numComponents == 0`).
* Tests du cœur : `parse.test` (parse-5.6, 15.4 ; nouveaux 5.6.1, 5.6.2), `parseOld.test`,
  `set.test`, `incr.test`, `expr.test`, `compExpr-old.test` : `"q"x` → `"q"=x` (l'erreur
  attendue reste « extra characters after close-quote »).
Jetons identiques à l'octet sur le corpus (seul `""x` et `"q"x` changent, qui étaient des
erreurs). Rien à faire pour Windows ni MSVC. Côté types : `tclAnnotObj.c` (une tête
substituée n'est pas lue à la compilation).

`exec` en lecture stricte (11 décembre, TIP 1 § 4) : `exec-strict.patch` (dans `ORDRE.txt`,
après `annot-guillemets`).
* `tclPipe.c` : `TclCreatePipeline` découpée — `ClassicRedirections` (la première passe
  d'origine, déplacée), `ClassicStages` (la coupe sur `|`), `PipeRun` (défauts et
  processus, par étapes en indices : `PipeStage`), la plomberie dans `PipeIO`. Nouveau :
  `StrictRedirections` (les têtes des mots : syntaxe validée sans rien ouvrir, puis les
  fichiers), `TclOpenCommandChannelObjv`, `TclPipeHeads` ; `result` et `null` réservés comme
  noms de canal (`{2>@}result` = `2>@1`, `null` = `/dev/null` ou `NUL`).
* `tclIOCmd.c` : `exec` passe en lecture stricte dès qu'un mot porte une tête ; un mot à
  tête n'est pas une option ; le `&` final n'est lu qu'en lecture classique.
* `tclInt.h` : les deux déclarations.
* `tests/exec.test` : exec-23.1 à 23.18 (portables : les programmes d'aide du test).
Sans tête, comportement identique (exec.test, ioCmd, io, chanio sans nouvel échec).
`TclCreatePipeline` garde sa signature (table des stubs internes). Rien à faire pour
Windows ni MSVC (`tclPipe.c` est générique). Côté types : `tclAnnotObj.c` (rection d'`exec` ;
`{>@}`, `{2>@}` ne sont plus pris pour l'ancienne forme `{T@notes}`, qui demande une lettre
avant le `@`).

L'arrière-plan `{&}exec` (11 décembre, TIP 1 § 4.2) : `exec-fond.patch` (dans `ORDRE.txt`,
après `exec-strict`).
* `tclIOCmd.c` : `exec` lit l'adverbe `&` sur `objv[0]` (comme `puts` lit `-nonewline`) ;
  il vaut le `&` final de l'ancienne syntaxe, qui reste lu par elle seule.
* `tclPipe.c` : `StrictRedirections` et `CreateStrictPipeline` reçoivent les drapeaux ;
  sans `TCL_STDOUT` (arrière-plan), `{>@}result`, `{2>@}result`, `{>&@}result` sont refusés
  avant toute ouverture.
* `tests/exec.test` : exec-23.19 à 23.24.
Rien à faire pour Windows ni MSVC. Côté types : `tclAnnotObj.c` (rection d'`exec` : l'adverbe
`&`).

L'encodage de `<<` et du résultat (11 décembre, TIP 1 § 3.9 et 4.3) : `exec-encodage.patch`
(dans `ORDRE.txt`, après `exec-fond`).
* `tclPipe.c` : `TclPipeParams` (les paramètres d'une tête qualifiée : `enc=X`, `binary`
  sur `{<<}` et `{>@}result`, aucun ailleurs ; vérifiés avant toute ouverture),
  `TclPipeParam` ; `PipeIO` reçoit le texte, son encodage ou le drapeau binaire ;
  `PipeRun` prépare les octets puis les écrit tels quels.
* `tclIOCmd.c` : `exec` lit les paramètres de `{>@}result` (`-encoding` du canal, ou
  `-translation binary` et le saut de ligne gardé) ; ils excluent l'option `-encoding`.
* `unix/tclUnixPipe.c`, `win/tclWinPipe.c` : `TclpCreateTempFileBytes` (comme
  `TclpCreateTempFile`, des octets déjà encodés ; sous Windows, `\n` → `\r\n` pour un texte,
  rien pour `binary`). **La version Windows n'a pas pu être compilée ici** : elle reprend
  ligne à ligne `TclpCreateTempFile`.
* `tclInt.h` : les déclarations. `tests/exec.test` : exec-23.25 à 23.36.
Rien à faire pour MSVC (pas de fichier nouveau). Côté types : `tclAnnotObj.c` et
`tclTypes.h` (les têtes qualifiées : `TclGetAnnotationParams`, `TclWordHeadCore`,
`annot NOM -params`).

La ligne de commande Windows (11 décembre, TIP 1 § 4.3 bis) : `exec-windows.patch` (dans
`ORDRE.txt`, après `exec-encodage`).
* `tclPipe.c` : les têtes d'argument `{"}`, `{%%}`, `{-raw}` dans `TclPipeHeads`
  (`ArgumentHead` les vérifie ; `{%%}` et `{-raw}` refusés hors Windows) ; un tableau
  `kinds` (`TCL_ARG_*`) parallèle à `argv`, passé par `PipeRun` à `TclpCreateProcessEx`.
* `tclInt.h` : `TCL_ARG_DATA/QUOTE/ENV/RAW`, `TclpCreateProcessEx`.
* `unix/tclUnixPipe.c` : `TclpCreateProcessEx` appelle `TclpCreateProcess`.
* `win/tclWinPipe.c` : `TclpCreateProcess` devient `CreateProcessImpl(…, kinds)` ;
  `StrictCommandLine` (`ArgvQuote` pour un `.exe`, `BatQuote` pour un `.bat`/`.cmd`,
  `cmd.exe /d /e:ON /v:OFF /c` lancé par `GetSystemDirectoryW` + `\cmd.exe`).
  **Non compilé ici** (pas de compilateur Windows) : relu, et `ArgvQuote`/`BatQuote`
  testés en natif contre les exemples de Microsoft et les règles de Zig/Rust. t179 et
  exec-23.42 à 23.45 l'exercent sous Windows.
* `tests/exec.test` : exec-23.37 à 23.45.
Rien à faire pour MSVC. Côté types : `tclAnnotObj.c` (`{"}` est une tête de mot).

La forme simple d'un ensemble (11 décembre, TIP 1, note § 6 bis point 4) :
`ensemble-simple.patch` (dans `ORDRE.txt`, après `exec-windows`).
* `tclInt.h` : `EnsembleConfig.simplePrefix`, `TclSetEnsembleSimple`.
* `tclEnsemble.c` : l'option `-simple` (création, configuration, lecture, liste
  complète) ; dans la répartition, sans argument ou premier argument marqué `{--}` : la
  forme simple (`EnsembleSimpleForm`, la marque lue puis retirée) ; `{--}` sans forme
  simple : erreur.
* `tclDictObj.c` : `dict` reçoit la forme simple `::tcl::dict::create`.
* Tests : `dict.test` (dict-1.1 change : `dict` seul rend `{}` ; dict-1.3 à 1.7),
  `namespace.test` (45.1, 47.5, 48.1 listent `-simple {}` ; 58.1 à 58.3).
Rien à faire pour Windows ni MSVC. Rien côté types.

Correction d'un test Windows (12 décembre) : `exec-windows-test.patch` (dans `ORDRE.txt`,
après `ensemble-simple`). exec-23.42 appelait le `.bat` sans tête, donc en lecture
classique, où `%` n'est pas échappé : il passe maintenant par `{|}`. Test seulement.

Un avertissement MinGW (12 décembre) : `exec-windows-fallthrough.patch` (dans `ORDRE.txt`,
après `exec-windows-test`). Dans `StrictCommandLine` (`win/tclWinPipe.c`), la chute
volontaire de `{"}` vers les données (pour un batch) est marquée par `TCL_FALLTHROUGH()`
au lieu d'un commentaire que `-Wimplicit-fallthrough` ne reconnaissait pas. Aucun
changement de comportement.

Tests Windows, suite (12 décembre) : `exec-windows-test2.patch` (après
`exec-windows-fallthrough`). Constaté sous Windows (MinGW, `msvcrt.dll`) : un guillemet
passé à un `.bat` arrive encodé `""` (la méthode de Rust et Zig, sûre pour `cmd.exe`) ;
relayé par `"%~1"` à un programme lié à `msvcrt.dll`, `""` referme les guillemets (UCRT
les garde ouverts) et deux arguments se recollent. `cmd.exe` n'a pas de règle pour décoder
un guillemet, ni un `.bat` : l'aller-retour exact ne vaut que sans guillemet ; ce qui
compte, rien n'est exécuté, tient. exec-23.42 teste l'aller-retour sans guillemet ;
exec-23.46 (nouveau) qu'un guillemet n'injecte rien ; exec-23.45 écrit
`{-raw}{"a b"c}` (`{-raw}"a b"c` était un mot entre guillemets suivi de `c`, refusé par le
parseur). Tests seulement.

Têtes qualifiées en forme famille (12 décembre) : `tetes-famille.patch` (après
`exec-windows-test2`). Les paramètres d'une tête s'écrivent comme ceux d'une famille
(TIP 1 § 3.9) : `{<<(enc=X)}`, `{<<(binary)}`, `{>@(enc=X)}result`, `{>@(binary)}result`.
La lecture est dans `tclAnnotObj.c` (fichier des types, livré entier) ; ce patch ne change
que des commentaires de `tclPipe.c` et `tclIOCmd.c` et les tests exec-23.25 à 23.36, et
ajoute exec-23.47 : l'ancienne forme `{{<<}enc=utf-8}` est refusée avec un message qui
donne la nouvelle.

Les notes entre parenthèses (13 décembre) : `notes-foret.patch` (après `tetes-famille`).
Les notes s'écrivent `{{T}(forêt)}mot`, `{(forêt)}mot` ; la lecture est dans les fichiers
des types (livrés entiers). Ce patch ne change que le message de `set x {zz}5` dans
`tclVar.c` : « write {(zz)} for a note » au lieu de `{{}zz}`.

Une donnée ou un appel (13 décembre) : `donnee-appel.patch` (après `notes-foret`).
`tclVar.c` : `set x {~}5` refuse une préposition (une valeur rangée est une donnée) au lieu
d'en prendre le contenu. `tclBasic.c` : une valeur de type `command` s'évalue comme un script
d'une commande, sans passer par sa chaîne (une commande `/l` construite par `call` garde les
têtes de ses mots). La commande `call` et les vérifications des listes typées sont dans les
fichiers des types.

Une tête de type sur l'argument liste (13 décembre) : `tete-liste.patch` (après
`donnee-appel`). `tclCmdIL.c` : `linsert` et `lreplace` passent un argument liste qui porte
une tête (`{command}$L`, `{list.int}$L`) au relais `TclListCmdTyped` (fichiers des types),
`lset` un nom de variable qui en porte une ; le cas particulier « un élément en fin » de
`linsert` n'est plus pris pour une valeur typée (il perdait les têtes d'un appel).
`tclVar.c` : même relais pour `lappend {T}nom` ; un appel sous contrat `command` est complété
par le chemin des listes (têtes gardées, rection vérifiée, variante `/l` gardée), et un appel
`/s` ou `/e` refusé.

Une expression évaluée comme un script (14 décembre) : `expr-eval.patch` (après
`tete-liste`). `tclBasic.c` : `TclEvalObjEx` passe aussi une valeur de type `expr` au relais
`TclTypedEvalScript` (fichiers des types), qui l'évalue comme la commande `(…)` : `eval $e`,
`uplevel 1 $c` rendent la valeur de l'expression, son bytecode gardé.

Le relais en un test (14 décembre) : `eval-un-test.patch` (après `expr-eval`). `tclBasic.c` :
`TclNREvalObjEx` ne pose plus trois questions (script ? commande ? expression ?) : un script qui
garde sa source (le nœud Source, fichiers des types) est remplacé par elle et s'évalue dans le
même appel, comme un texte ordinaire ; sinon `TclTypedEvalObj` (en ligne, `tclTypes.h`) dit si la
valeur s'évalue et comment. `TclArgumentGet` cherche la position d'une valeur typée sur sa
source (le littéral de l'appelant) : `uplevel 1 $corps` donne la position TIP 280 sans seconde
recherche.

Le préfixe `{|<}` (14 décembre, TIP 1) : `deplacer.patch` (après `eval-un-test`). `tcl.h` : le
jeton `TCL_TOKEN_MOVE`. `tclParse.c` : `ParsePrefixKind` reconnaît `{|<}` (`PREFIX_MOVE`), le mot
doit être une substitution de variable seule (erreur d'analyse sinon) ; `TclSubstTokens`
l'évalue par `TclMoveVar` (fichiers des types). `tclCompile.c` : `TclCompileTokens` le compile en
`::tcl::move NOM ?INDICE?`. `tclTest.c` : `testparser` nomme le jeton `move`.

Les significations enregistrées (14 décembre, TIP 1) : `significations.patch` (après `deplacer`).
`tclCmdIL.c` : `lsearch` admet `{glob}`. `tclCmdMZ.c` : dans `switch`, un motif annoté (`{~}`,
`{glob}`, `{eq}`, `{==}`) choisit sa sorte pour sa branche. `tclProc.c` : `uplevel {^}$n` (un
niveau, sans deviner) et `uplevel {--}$script` (le script).

`puts` et les sources (14 décembre, TIP 1) : `puts-sources.patch` (après `significations`).
`tclIOCmd.c` : `puts {<}$f` copie le fichier (`{<(enc=E)}` : son encodage), `puts {<@}$c` le
reste du canal, `puts {<<}$t` le texte ; copie par blocs.

Les destinations de `puts` (14 décembre, TIP 1) : `puts-destinations.patch` (après
`puts-sources`). `tclIOCmd.c` : `PutsAnnotated` : une destination annotée (`{>}`, `{>>}`, `{>@}`)
n'importe où, plusieurs données (sources ou chaînes) écrites bout à bout ; sans tête, le chemin
habituel.

Le message de `puts` (14 décembre) : `puts-message.patch` (après `puts-destinations`). Un premier
mot pris pour le canal par sa place, qui n'en est pas un : le message indique `{<<}` ou `{>@}`.

Les marques déclarées par une procédure (17 décembre, TIP 1) : `marques-proc.patch` (après
`puts-message`). `tclProc.c` : `TclCreateTypedProc` appelle `TclMarksStrip` (les parenthèses des
déclarations retirées, les marques gardées), `Tcl_ProcObjCmd` appelle `TclMarksApply` une fois la
commande créée (la rection posée).

Les marques des méthodes et des lambdas (17 décembre, TIP 1) : `marques-methodes.patch` (après
`marques-proc`). `tclInt.h` : le champ `markSpec` de `Proc`. `tclProc.c` : pris à la création
(`TclMarksTake`), gardé par les copies, rendu à la destruction ; `InitArgsAndLocals` vérifie les
marques à la liaison quand le nom compte plus d'un mot (`TclMarksCheckBinding`).

Une liste fait des données, aussi compilée (17 décembre, TIP 1) : `liste-donnees.patch` (après
`marques-methodes`). `tclExecute.c` : `INST_LIST`, `INST_LIST_CONCAT` et `INST_LREPLACE4`
refusent une marque d'appel (`TclDataMarkCheck`) quand un élément est une enveloppe de mot.

`%`, le motif glob, et `exec {%}motif` (17 décembre, TIP 1) : `motif-glob.patch` (après
`liste-donnees`). `tclCmdIL.c` : `lsearch {%}` (glob). `tclIOCmd.c` : `Tcl_ExecObjCmd` remplace
chaque `{%}motif` par les noms des fichiers (`Tcl_GlobObjCmd` ; aucun : erreur), puis appelle
`ExecObjCmdInner` en lecture stricte. `tclPipe.c` : la variable de `cmd.exe` s'écrit `{%%}NOM`
(`PH_ENV`) ; `PH_GLOB` refusé s'il atteint le pipeline. `win/tclWinPipe.c` : le message
`{%%}NOM`. `tests/exec.test` : exec-23.40, 23.43, 23.44 en `{%%}`, exec-23.46 et 23.47.

Le lien `{&}` (17 décembre, TIP 1) : `lien.patch` (après `motif-glob`). `tcl.h` :
`TCL_TOKEN_LINK` (8192). `tclParse.c` : `PREFIX_LINK`, sauf sur le mot de commande (`{&}exec`
reste l'annotation) ; `TclSubstTokens` appelle `TclLinkWord`. `tclCompile.c` : `::tcl::link MOT`.
`tclTest.c` : le jeton `link`. `tests/parse.test` : parse-30.1 à 30.3.

Un nom typé garde son type (17 décembre) : `nom-annote.patch` (après `lien`). `tclVar.c` :
`TclObjLookupVarEx` cherche une variable dont le nom est une valeur annotée par une copie de son
texte (la recherche rangeait son analyse dans l'objet : `upvar 0 $lien L` ou `set $vn`
effaçait le type du lien).

`{|<}` et le mot de commande (17 décembre) : `deplacer-mot.patch` (après `nom-annote`).
`tclParse.c` : `PREFIX_MOVE` seulement sur un argument, comme `PREFIX_LINK` ; sur le mot de
commande, `{|<}` est l'annotation de la commande. `parse.test` : parse-30.4.
