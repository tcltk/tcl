# TIP 1 (Annotations) — note de conception, cas d'étude

*6 décembre 2026, soir. Note de travail : les décisions prises, les pistes, ce qui reste à
trancher. Elle précède le texte de la TIP.*

## 0. Ce que les annotations apportent (synthèse)

Une annotation est un **canal d'information séparé des données**, attaché à un mot. Deux
axes la caractérisent : **qui la lit** (le verbe, l'argument) et **combien de temps elle
vit** (l'appel, ou la valeur).

| Forme | Durée | Lue par | Ce qu'elle permet |
|---|---|---|---|
| Adverbe `{-x}cmd` | l'appel | le verbe | faire évoluer une commande sans toucher à son arité ; options par appel (`{&}exec`, `{-nonewline}puts`, `dict "-default=$v"get`) |
| Préposition `{x}arg` | l'appel | la commande, pour cet argument | un mode par argument (`{~}motif`) ; séparer la syntaxe des données (`{>}`, `{--}`, `{"}`) |
| Tête qualifiée `{x(p)}arg` | l'appel | la commande | paramétrer une préposition (`{<<(enc=X)}`) |
| Type `{int}x` | le contrat | la variable, la procédure | vérification, conversion, sommes, étiquettes |
| Note `{(k=v)}` | la valeur | quiconque la reçoit | des métadonnées qui voyagent : NULL, unités, provenance |
| Préfixe générique `{*}`, <code>{&#124;}</code>… | l'appel | le parseur | des traits de langage sans syntaxe nouvelle |

Deux garanties transversales : **la règle stricte** (une tête non régie est une erreur,
jamais un sens deviné ; un interpréteur ancien refuse une tête inconnue au lieu de la mal
lire, ce qui rend toute évolution future sûre) et **le coût nul** sans annotation (moins de
1 %, mesuré).

**Opportunités** (les quatre premières sont les arguments les plus forts devant le TCT :
outillage, performance, migration, sécurité) :

1. *Analyse statique.* Les têtes sont dans les jetons du parseur : un vérificateur
   (Nagelfar) contrôle types et rection sans exécuter ; la documentation lit les
   signatures.
2. *Performance.* Un type déclaré spécialise le bytecode (arithmétique entière sans
   passage par la chaîne) ; une préposition littérale choisit le code à la compilation
   (`lsearch {eq}x`) ; dispositions de données (AoSoA).
3. *Migration.* Un adverbe demande le comportement nouveau d'une commande pour un appel,
   sans casser l'ancien (la lecture stricte d'`exec` en est l'exemple).
4. *Sécurité.* « La donnée ne choisit jamais » (redirections, ligne de commande Windows,
   sous-commandes) ; une note de provenance (`{}source=reseau`) suivrait la valeur, et
   `exec {-raw}`, `eval`, `uplevel` pourraient refuser une donnée ainsi marquée.
5. *Interfaces C (FFI).* `proc {int}f {{double}x}` est déjà une signature C (critcl,
   cffi, Ffidl).
6. *Passage par référence.* `{&}` (réservé) : une variable passée sans `upvar`.
7. *Arguments nommés.* Les étiquettes `{/nom}`, des sommes aux procédures et commandes C.
8. *Internationalisation.* Une marque des chaînes à traduire (`{msg}"Bonjour"`), extraite
   par des outils.
9. *Unités.* `{}unit=kg`, vérification des dimensions.
10. *Le besoin existe déjà.* Expect a inventé ses options par motif (`-re`, `-gl`, `-ex`) ;
    les langages dédiés (Tk, configuration, gabarits) gagnent une troisième dimension de
    syntaxe sans parseur ; tdbc : paramètres typés, NULL distinct de la chaîne vide ;
    littéraux typés (`{date}2026-12-11`, une expression régulière compilée une fois).

### 0 bis. Au-delà des variables : les autres structures de Tcl

En Tcl, toute structure s'atteint par un **nom** (une chaîne). Le type d'une variable est
un contrat sur ce que contient un nom ; ses analogues sont de deux sortes : un **contrat sur
la structure**, déclaré par une tête sur le mot qui la nomme à sa création (comme
`set {int}i`), et un **type de référence**, qui vérifie qu'un nom désigne une structure
vivante de la bonne espèce.

| Structure | Analogue du type | État |
|---|---|---|
| variable scalaire | `set {int}i 0` | fait |
| lien de variable | `{var.T}n` (argument : `upvar` automatique, cible vérifiée) | fait ; `upvar 1 {int}x y`, `global {int}g`, `variable {int}n` : pistes |
| tableau | type des éléments, domaine des clés | piste |
| procédure, méthode TclOO | signature : arguments et retour typés | fait (v16p, v17j) |
| commande C | la rection (forme de l'appel) ; la signature déclarée manque | rection faite |
| rappel (`after`, `trace`, `chan event`, `-command`) | type fonction (`fn(SIGNATURE -> R)`, notation à fixer) : l'arité vérifiée à l'enregistrement, pas dans `bgerror` | piste |
| objet TclOO | la classe comme type, `{Compte}c` ; sous-typage par héritage | piste (`CONCEPTION-facettes.md` § 6) |
| sorte d'objet (métaclasse) | **facettes** : une sorte (`meta.class`) fixe les domaines qu'une classe doit déclarer (propriétés, références, étants, actants…), une classe est une valeur de sa sorte et le type de ses instances | conçu, prototype en Tcl dans VolɷDuctus (`CONCEPTION-facettes.md`) |
| espace de noms | l'interface : exports et variables typées ; un espace scellé | piste |
| cadre d'appel | les locales typées (la signature) ; le niveau en adverbe `{#0}uplevel` | en partie |
| coroutine | le type de ce qu'elle rend par `yield` | piste |
| canal | le contrat de contenu (encodage, binaire) à l'ouverture, `{-encoding=utf-8}open` | fait pour `exec` (§ 4.3) |
| dict, table de hachage | types de clé (déjà en C) ; les produits servent d'enregistrements | en partie |
| représentation interne (`Tcl_ObjType`) | remontée au script par le système de types | la base |
| interpréteur | ses capacités : quelles têtes et quels préfixes il admet | § 6 bis, point 5 |
| traces | un type est une trace d'écriture déclarative ; `{@…}` une note d'instrumentation | rapprochement |

**Les références généralisées.** État du prototype :

* `var.T` est une vraie référence : la valeur est le nom qualifié de la variable
  (`set {var.int}r B` range `::B`), le type porte le contrat de la cible, les chemins la
  suivent à la lecture, `type deref` en prend un instantané ; en argument, `{var.int}v`
  fait l'`upvar` et vérifie la cible (« expected integer but got "abc" »). Comme `upvar`,
  un lien vers une variable absente est accepté ; la lecture échoue.
* `*(origine,repr,null=…)` : les liens à l'intérieur des structures binaires (décalages,
  lien nul) ; la distinction présente / nulle / inexistante reste à faire (MANUEL).
* `cmd` n'est pas un type de valeur : seulement le prédicat `expr {$c is cmd}` et la sorte
  d'un paramètre de type générique.
* `chan`, `ns`, `class`, `object`, `fn` : rien encore ; `{&}` est réservé.

Le cœur a déjà, en interne, des références typées qui mettent en cache une résolution :
`cmdName` (commande, avec époque), `nsName` (espace de noms), `localVarName`,
`parsedVarName`. Une famille de références sur le modèle de `var.T` les exposerait : une
valeur est un nom, qualifié à la création ; le type dit l'espèce de structure et le
contrat sur elle ; on la suit, on la vérifie. Questions : vérifier l'existence à la
création ou à l'usage (`var` : à l'usage, comme Tcl) ; suivre le **nom** ou l'**identité**
(un `Tcl_Command` survit à `rename`, un nom non) ; qualifier un rappel à son
enregistrement, ce qui réglerait le défaut classique d'un `after 100 foo` résolu dans
l'espace global (aujourd'hui `namespace code`).

### 0 ter. Les arguments exécutables : le verbe et le script

Beaucoup de commandes prennent du **code** en argument : un script (`proc`, `apply`,
`foreach`, `lmap`, `catch`, `try`, `uplevel`, `namespace eval`, les corps de `switch`),
une expression (`if`, `while`, `for`, `expr`), ou un rappel (`after`, `trace`,
`chan event`, `lsort -command`, les options `-command`). Aujourd'hui, seul le compilateur
le sait, commande par commande, en dur ; une procédure écrite en Tcl qui prend un corps
(une structure de contrôle maison) reçoit une chaîne et l'évalue par `uplevel`. Typer ces
arguments rend la chose **déclarative** : les outils savent quels mots sont du code, une
procédure peut déclarer `{script}corps` ou `{expr}condition`, le code se compile et se
vérifie une fois.

**Deux espèces, pas trois.** Ce qui sépare les arguments exécutables, c'est la façon
dont celui qui les reçoit s'en sert :

| Espèce | Celui qui la reçoit | Où le code s'exécute |
|---|---|---|
| le **verbe** (rappel) | complète le préfixe par ses arguments | là où il l'appelle, souvent au niveau global (`after`, `trace`) |
| le **script** | l'évalue tel quel | dans un cadre donné, le plus souvent celui de l'appelant |

L'expression n'est pas une troisième espèce. Avec la TIP 759, `(…)` est une commande :
`apply {{x} {($x*2)}}` est une lambda dont le corps est une expression. Une expression est
donc un script réduit à une seule commande `(…)`, et `{expr}c` est une **restriction** de
`script`, comme un prédicat. Elle ne se distingue pas non plus par le flot de contrôle :
une expression rapporte un `break` par un script imbriqué
(`while 1 { set v [expr {[break]}] }` sort de la boucle, vérifié).

Deux niveaux pour le script :

* **L'appel complet** (la phrase) : le type `command` du script structuré (§ 6 quater),
  fait. Variantes `/l` (une liste déjà construite), `/s` (un morceau de script), `/e`
  (une expression, bytecode gardé sur l'objet) ; `script` est une liste de commandes.
* **Le verbe** (`verb`, décidé le 13 décembre : il reprend la grammaire du § 3.8 et
  s'oppose à `script`. Écartés : `callable`, qui ferait écho à `call`, lequel construit un
  appel complet, et suggérerait qu'une expression en est un ; `cmd`, trop proche de
  `command`) : le verbe et ses premiers arguments, un **préfixe de commande** au sens du
  wiki (une suite de mots à laquelle on ajoute des arguments avant d'évaluer), que
  l'appelant complète. C'est le rappel. La TIP 284 (`invoke`, `namespace invoke`, à l'état
  de brouillon, cible 9.1) donne la façon d'appeler un préfixe par invocation plutôt que
  par évaluation ; `{verb}` dit qu'une valeur en est un, vérifié à l'entrée : les deux se
  complètent (`{*}$f $x` sur un `verb` pourrait invoquer la commande résolue).

**Les espèces de verbes.** C'est une somme dont la variante n'est pas déclarée mais
**constatée à l'entrée** : pour un nom, `info cmdtype` (TIP 426) donne déjà `proc`,
`native`, `alias`, `ensemble`, `coroutine`, `object`, `import` (vérifié), et une
extension enregistre les siens (`Tcl_RegisterCommandTypeName`) ; ce qui n'a pas de nom,
un préfixe `apply {args corps ?ns?}`, est une `lambda`. L'espèce est un visa, comme un
prédicat : une procédure redéfinie ensuite en alias ne change pas la valeur déjà
certifiée.

* **Restreindre** : `{verb/coroutine}gen` (un générateur), `{verb/object}o` (que
  `obj(Classe)` restreindra, voir les facettes).
* **Qualifier selon l'espèce**, dans l'espace de noms de celui qui écrit (pour un
  paramètre : l'appelant) : un nom devient pleinement qualifié (`tic` écrit dans
  `::minuterie` → `::minuterie::tic`) ; une lambda reçoit son espace de noms s'il manque
  (`apply {{x} {f $x}}` → `apply {{x} {f $x} ::ns}`). C'est ce que font aujourd'hui
  `namespace code`, et dans TclOO `callback`/`mymethod` (repris de snit et ooutil, et qui
  ne vérifie pas que la méthode existe) : le besoin existe trois fois.
* **La signature attendue** (13 décembre) : `{verb(signature, retour)}`. La signature
  s'écrit comme celle d'une procédure : un produit, la liste typée d'une procédure typée
  (`{verb({{string}a; {string}b}, int)}cmp`, `{list.T}args` pour la fin variable), ou
  une liste, les arguments d'un `proc` ordinaire (`{verb({a {b 0} args}, string)}f`) ; le
  retour est optionnel (absent : pas de contrainte). Les noms servent la lecture, la
  comparaison est positionnelle. Une signature se nomme : `type def comparateur
  {verb({{string}a; {string}b}, int)}`.
* **Les facilités des signatures typées** (13 décembre, avec l'utilisateur) : variadique
  n'importe où (TIP 288, répétitions d'un produit), liens `{var.T}` des deux côtés (le
  receveur qui passe des noms, comme `trace`, l'écrit `{var.U}x`), défauts dans la signature
  attendue, pas d'options (refusées), `--` ajouté après les options du préfixe d'une
  procédure typée à options (le piège : `lsort -command cmpO {-no …}` lisait `-no` comme
  `-nocase`), retour déplié (`{{*}T}`) compté comme non déclaré. Réalisation : `VerbParams`
  (fixes avant, groupe variadique, fixes après), `VPAssign` (TIP 288), `VPMatch` (les nombres
  que la signature peut donner), `ProcOptWalk`.
* **Les mots du préfixe, les ensembles, le verbe complété** (14 décembre) : chaque mot du
  préfixe contre le paramètre qu'il remplit (avec ou sans signature ; rangé typé s'il entre ;
  un lien n'est pas vérifié, son nom désigne une variable du cadre de l'appel) ; la
  sous-commande d'un ensemble (liste de sous-commandes, table, ou commandes exportées ; un
  ensemble à paramètres ou à gestionnaire `unknown` attend l'appel), suivie jusqu'à la
  commande visée ; un verbe d'une autre signature relu contre le type du contrat. Compléter
  un verbe sous contrat est une application partielle : le mot ajouté compte pour la
  signature, ce qui est le sens voulu.
* **Plus tard : la rection attendue** (13 décembre, noté avec l'utilisateur, pas réalisé).
  Un receveur qui construit un appel à la manière d'`exec` (`{*}$cmd {>>}journal.log`)
  exige que la cible régisse ses têtes. Aujourd'hui, le contrat les laisse passer et la
  rection de la cible les vérifie à l'appel, avec un message net. Pour l'exiger dès
  l'entrée : un troisième paramètre de la famille, la liste des têtes à régir,
  `verb(signature, retour, rection)` (`type def tuyau {verb({args}, {}, {| > >> --})}`),
  comparé à la table de la cible (`annot admit` ; une commande qui accepte toute tête
  passe). Pas dans les champs de la signature : une préposition est la tête d'un mot, pas
  un paramètre, et `{>>}out` s'y lirait comme un type.
* **Vérifier là où le code finit en bytecode**, selon l'espèce : une procédure ou une
  lambda typée, à l'entrée : les mots du préfixe remplissent ses premiers paramètres, les
  types ajoutés doivent entrer dans les suivants (nombre, défauts, `args`), le retour
  déclaré dans le retour attendu ; **un type qui n'entre pas est refusé à l'entrée**
  (décidé : un `string` fourni à un paramètre `int`), sauf conversion `type convert`
  déclarée. Une procédure ou une lambda non typée : l'arité. Un alias se suit jusqu'à sa
  cible ; un ensemble vérifie la sous-commande si le préfixe la contient ; une commande C
  n'a que sa rection, sauf signature déclarée. Une coroutine : son existence seulement,
  car son arité dépend de sa dernière suspension (`yield` : 0 ou 1 argument ; `yieldto` :
  autant qu'on veut, vérifié ; `yieldm`, l'ancêtre non officiel de la 8.6, n'existe
  plus). **À l'appel**, pour toutes les espèces, la signature est un contrat : les
  arguments ajoutés lus dans leur type, le résultat vérifié contre le retour attendu ;
  c'est le cas ordinaire aujourd'hui (décidé : une cible sans retour typé, la majorité,
  est vérifiée au retour, pas refusée).
* **Une commande introuvable est une erreur à l'entrée** (règle stricte). Question : un
  rappel enregistré avant la définition de sa procédure ; accepter sans vérification un
  nom déjà pleinement qualifié ?

**L'arbre de l'expression.** Une expression de la TIP 759 se lit en un arbre binaire
canonique ; c'est déjà ce que compilent les prédicats (`int(($ < 100))`) et le moteur de
`type map`. Il devient la représentation interne d'une valeur `{expr}`, et d'une lambda
dont le corps est `(…)`. Le gain le plus net : **vectoriser à travers un verbe**.
Aujourd'hui `proc appliquer {{verb}f; {list}L} { lmap x $L {{*}$f $x} }` ne se vectorise
pas, le moteur ne voit qu'un appel opaque ; si l'espèce constatée est une lambda à corps
`(…)`, `appliquer` peut confier l'arbre au moteur de `type map`, à la vitesse d'une
boucle écrite en ligne. L'arbre permet aussi de comparer deux expressions par leur
structure (un visa, un cache).

**Le cadre d'évaluation.** Une structure de contrôle maison écrit aujourd'hui
`uplevel 1 [list expr $c]` : le `list` reconstruit une chaîne à chaque tour et perd le
bytecode gardé sur l'objet. Un paramètre `{expr}c` ou `{script}corps` garde le code
compilé et sait qu'il s'évalue chez l'appelant : `uplevel 1 $c` et `eval $c` reconnaissent
le type. Une valeur `expr` évaluée comme un script est l'expression (la commande `(…)` de la
TIP 759) ; un texte donné à `{script}` devient un script, commande par commande (des
`command/words`, commentaires sautés), et s'évalue par ce texte même, gardé compilé :

```tcl
proc tantque {{expr}c; {script}corps} {
    while {[uplevel 1 $c]} { uplevel 1 $corps }
}
tantque {$k < 3} { incr k }
```

Écarté : une commande dédiée (`evalhere $c`) ; le type suffit, et les codes de retour
(`break`, `return`) restent ceux d'un `uplevel` ordinaire.

**La source gardée : le nœud (Type, (Valeur, Source)).** Une valeur typée évaluable garde
à côté de son contenu le texte qu'elle évalue : l'enveloppe typée pointe alors sur un nœud
`Source(V, src)` au lieu de V. Ce nœud est un cache, jamais rendu : les lecteurs du contenu
le traversent (une comparaison de pointeur, +0,15 % d'instructions sur les fuzzers), les
détenteurs de la référence voient la case. Il n'est valide que tant que la valeur a sa
chaîne : une écriture de V efface la chaîne, et une chaîne refaite repart de V en retirant
le nœud. Une copie le recopie avec la source partagée. `src` est **l'objet même passé par
l'appelant** quand la valeur vient d'un texte : le littéral, qui garde son bytecode d'un
appel à l'autre (une compilation en tout, comme `uplevel 1 $corps` en Tcl habituel), et que
la TIP 280 retrouve par son adresse tant que l'appel dure (`info frame` donne le fichier et
la ligne dans le corps). La chaîne de la valeur est ce texte, commentaires compris ; une
valeur construite (`call`, liste de commandes) ou modifiée reçoit un texte recomposé à sa
première évaluation. L'évaluation est un appel terminal (`TclNREvalObjEx`,
`Tcl_NRExprObj`) : un `yield` dans le corps ou la condition passe. Un script qui contient
une commande `/l` reste évalué commande par commande (ses mots gardent leurs têtes), sans
pile C lui non plus : une chaîne de rappels NR, chaque commande rendue au moteur
(`TclNREvalObjv` pour `/l`, `TclNREvalObjEx` sur la source d'une commande en texte,
`Tcl_NRExprObj` pour `/e`) avec le rappel de la suivante ; un `yield` y passe, et une
récursion de 20 000 niveaux à travers de tels scripts tient comme en Tcl habituel.
Le nœud dit aussi comment s'évaluer (deux types : script, expression) : le relais du cœur ne
lit rien d'autre. Un script qui garde sa source est remplacé par elle dans le même
`TclNREvalObjEx` ; la recherche de position TIP 280 d'`uplevel`, `eval` se fait sur la
source. Le coût d'une évaluation est celui du Tcl habituel, à une trentaine d'instructions
près ; une condition `{expr}` est plus rapide que `[list expr $c]`. La lecture en texte
(`string range`, `expr $e`) passe par la même source : il n'y a plus d'anneau de sources.
Écarté : une table annexe indexée par l'objet (recherche à chaque évaluation, invalidation
à la main, une recompilation par copie et par appel).

**La TIP 280 et la position du code.** La TIP 280 (`info frame`, lignes de `errorInfo`)
est citée environ 180 fois dans 17 fichiers de `generic/`. Toute sa complication vient
d'une seule cause : une commande qui reçoit un mot ne sait pas si c'est du code, et il
faut pourtant retrouver, quand `uplevel`, `eval`, `catch` ou une structure maison
l'évalue, de quelle ligne de quel fichier il vient. D'où des tables annexes indexées par
l'adresse des objets (`lineLAPtr`, `lineLABCPtr`), remplies et vidées autour de chaque
appel qui a des littéraux (`TclArgumentEnter`, `TclArgumentBCEnter`), la recopie de la
ligne de chaque corps imbriqué dans les fonctions de compilation en ligne, et le suivi
des continuations (`ContLineLoc`). Le besoin d'origine n'était pas seulement l'erreur
tardive : le débogueur et le vérificateur du Tcl Dev Kit. Avec des arguments typés comme
code, la position peut être **portée par la valeur**, fixée à l'analyse, au lieu d'être
retrouvée par l'adresse de l'objet. Difficulté : la table des littéraux partage un même
objet entre les occurrences d'un même texte (c'est pourquoi la TIP 280 passe par des
tables qu'on remplit et qu'on vide) ; il faudrait un objet par occurrence pour les mots
typés comme code. À vérifier avec l'enveloppe de mot ; à démontrer avant d'en faire un
argument.

**Les cousins : les petits langages compilés.** Les expressions régulières (`{~}`, déjà
là), les motifs de `glob` et `string match`, les gabarits de `format`, `scan`,
`binary format`/`scan` et `clock format`/`scan` ne sont pas exécutables, mais posent le
même problème : des chaînes qui se compilent et ne se vérifient qu'à l'usage. Les typer
permet de compiler une fois et de vérifier à l'entrée, et aux outils de savoir ce qu'ils
lisent. Points à voir.

Usage :

```tcl
proc toutes {{int}ms; {verb}rappel} { after $ms $rappel }
namespace eval minuterie { toutes 1000 tic }        ;# ::minuterie::tic, vérifié ici
proc quand {{string}evenement; {verb}g} { lappend ::gestionnaires($evenement) $g }
proc appliquer {{verb}f; {list}L} { lmap x $L {{*}$f $x} }
appliquer {apply {x {($x * 2)}}} $L                  ;# lambda à corps (…) : vectorisable
proc tant_que {{expr}c; {script}corps} { … }         ;# une structure de contrôle maison
```

Ordre de réalisation : (1) le type `verb` sans signature : existence, qualification dans
l'espace de noms de celui qui écrit (pour un paramètre, l'appelant), espèce en variante
(`TclVerbNormalize`, `tclTypeProc.c` ; fait le 13 décembre, t185 ; un nom pleinement
qualifié introuvable est accepté, `verb/unresolved`) ; (2) la signature à l'entrée (fait
le 13 décembre : `verb` est une famille, `type def {::verb({string}sig = {}, {string}ret =
{})}` ; `TclVerbCheckSignature`, `VPMatch` ; un verbe complété perd sa signature, sans quoi
`lsort -command`, qui complète le préfixe pour l'appeler, le refuserait ; reste : le type des
mots du préfixe contre les paramètres qu'ils remplissent, la sous-commande d'un ensemble) ;
(3) le contrat à l'appel (fait le 13 décembre, décidé avec l'utilisateur : dans le
préfixe, `::tcl::verb::call SIGNATURE RETOUR PRÉFIXE`, que tous les receveurs appellent
sans le savoir ; écarté : une interception à l'évaluation, que `after`, `trace` et `{*}`
contournent ; « on a déjà des sommes, des produits et des dict où des termes sont remplis
automatiquement », il suffit que `set c` soit comme `$c`) ; puis `{script}` et `{expr}` en paramètres, puis la
vectorisation à travers `{verb}`.

## 1. Deux niveaux de préfixes

Un mot peut porter un préfixe `{…}` collé (`{X}mot`). Deux niveaux, à ne pas confondre :

* **Générique** : traité par le **parseur**. Le préfixe change la façon dont le mot est
  produit, ou s'il existe. Il a le même sens partout. Exemple : `{*}`.
* **Local** : porté par le mot jusqu'au **receveur** (une commande, le constructeur d'un
  type, la signature d'une procédure), qui l'interprète. Son sens dépend du receveur.
  Exemples : les étiquettes `{/nom}`, les types `{T}`, les motifs `{~}`.

Règle des signes : un préfixe **générique** est fait de ponctuation seulement (il ne doit
jamais rencontrer un nom de type ou de note). Un préfixe **local** peut contenir des lettres
(`{eq}`) : le receveur lit le texte brut avant toute résolution de type.

## 1 bis. Ce que l'arité bloque (motivation)

Quand la syntaxe d'une commande tient au **nombre** et à la **place** de ses mots, plus
aucun mot ne peut devenir une option : n'importe quel mot peut être une donnée. Beaucoup de
commandes de Tcl sont figées pour cette seule raison. Les annotations ouvrent deux places
nouvelles, qui ne sont jamais des données :

* **l'adverbe**, sur le mot qui nomme le verbe : une option de la commande (`{-x}cmd`) ;
* **la préposition**, sur un argument : une option de cet argument (`{x}arg`).

Le type accolé au nom de variable relève du même principe : sans annotation, on aurait
écrit `set -type int -- i 0`, ce que `set` ne peut pas accepter (`set -x 1` crée une
variable `-x`). `set {int}i 0` met l'information sur le mot qu'elle qualifie.

La TIP 1 apporte le **mécanisme** ; chaque évolution de commande qu'il rend possible est
une TIP à part (des dizaines). Celles qu'on montre ici servent de preuve : `set` (les
types), `lsearch` (les prépositions), `puts` (l'adverbe), `exec` (tout : redirections,
arrière-plan, encodage, ligne de commande Windows). Les écritures ci-dessous sont des
illustrations ; *(vérifié)* : constaté sur l'arbre.

**1. Une suite de données en fin de commande : aucune option possible.**

* `dict get d ?clé…?` : pour un défaut, il a fallu une sous-commande nouvelle, `dict getdef`
  / `getwithdefault` (TIP 342). Avec un adverbe : `dict "-default=$v"get $D k0 k1`.
* `lindex liste ?indice…?` : même besoin, même blocage : `{-default=x}lindex $l 5`.
* `lappend`, `append`, `list`, `concat`, `string cat` : `lappend v -unique a` ajoute le mot
  `-unique` *(vérifié)* ; `{-unique}lappend v a`.
* `lset var ?indice…? valeur` : pas de mode « créer les niveaux manquants ».
* `eval`, `uplevel`, `namespace eval`, `after ms script…`, `expr` : arguments concaténés,
  aucune option possible (`{-repeat}after 1000 cmd`).

**2. Un argument optionnel qui se confond avec une donnée.**

* `uplevel ?niveau? cmd`, `upvar ?niveau? …` : le manuel l'écrit (« Level cannot be
  defaulted if the first command argument is an integer or starts with # ») ; `uplevel $c`
  avec `c = 2` donne « bad level "2" » *(vérifié)*. Le niveau en adverbe : `{#0}uplevel $s`.
* `puts ?-nonewline? ?canal? texte` : `puts -nonewline` seul affiche « -nonewline »
  *(vérifié)* ; aucune option nouvelle possible (`-encoding`). `{-nonewline}puts` (§ 3.8).
* `set var ?valeur?`, `incr var ?n?` : l'arité distingue lecture et écriture ; pas de place
  pour une lecture avec défaut : `{-default=0}set v`.
* `read ?-nonewline? canal` / `read canal n` : arité et option mêlées.
* `switch ?options? chaîne motif corps…` : `--` obligatoire si la chaîne commence par un
  tiret, un seul mode pour tous les motifs ; avec des prépositions, le mode par motif :
  `switch $x {~}^a {…} {eq}b {…}` (la forme à corps entre accolades est une liste : A2).

**3. Une arité fixe, sans place pour une option.**

* `proc nom args corps` : les procédures typées passent déjà par une tête sur le nom
  (`proc {T}nom`) ; c'est la place des évolutions (arguments nommés…).
* `foreach`, `lmap`, `while`, `for` : `{-index=i}foreach x $l {…}`.
* `open nom ?accès? ?permissions?` : l'encodage ne se règle qu'après coup :
  `{-encoding=utf-8}open $f`.

**4. Des options de commande qui concernent un argument.**

* `lsearch`, `string match`, `regexp`, `regsub` : le mode vaut pour la commande, `--` est
  obligatoire devant un motif en tiret ; la préposition attache le mode au motif (`{~}`,
  `{eq}`, fait pour `lsearch`), `{--}` vaut pour un mot.
* `file delete -force -- $f`, `glob` : même `--` défensif, remplacé par `{--}`.
* `exec` : la démonstration complète (§ 4).

**Des besoins concrets : appeler Python.** Les écueils d'un appel de programme externe
précisent les besoins. Sous Windows, `python.exe` peut être un alias d'exécution du
Microsoft Store, qu'`exec` ne sait pas lancer (ticket Tcl 4f0b5767ac), ou le redirecteur
qui propose d'installer Python. Jusqu'à Python 3.14, stdin et stdout suivent la locale
(cp1252 sous Windows) : `{<<(enc=cp1252)}`, `{>@(enc=cp1252)}result` (§ 4.3) ; Python 3.15
(octobre 2026) passe à l'UTF-8. Un dialogue par `open |python` reste muet sans `-u` ou
`PYTHONUNBUFFERED=1`. Les avertissements sur stderr font échouer `exec` (`{2>@}stderr`).
`python -c "…"` traverse la ligne de commande Windows intact en lecture stricte
(§ 4.3 bis). D'où un besoin que rien ne couvre : **l'environnement par appel**. Régler
`PYTHONUTF8` ou `PYTHONUNBUFFERED` pour un seul appel oblige aujourd'hui à modifier
`::env`, donc l'environnement de tout le processus ; une section de tête le dirait sur
l'appel, `{|(env.PYTHONUTF8=1)}python …` (une TIP à part, comme le délai).
Le Mac donne le même besoin, plus pressant : une application lancée depuis le Finder ou
le Dock (un `wish` empaqueté) reçoit le `PATH` réduit de `launchd`
(`/usr/bin:/bin:/usr/sbin:/sbin`), sans `/opt/homebrew/bin` ni `/usr/local/bin` ; le même
`exec python3` marche depuis le Terminal et échoue (ou trouve un autre programme) depuis
l'application. Un `PATH` par appel (`{|(env.PATH=…)}`) ou un chemin complet le règlent.

**5. Les ensembles.** L'adverbe va sur le dernier mot du nom, celui qui nomme le verbe :
`dict "-default=$v"get $D k0 k1` (voir § 6 bis, point 4).

## 2. Table de réservation

| Préfixe | Niveau | Sens | Rattachement | État |
|---|---|---|---|---|
| `{*}` | générique | développement d'une liste en mots | Tcl 8.5 | existant |
| `{#}` | générique | mot-commentaire, effacé (scripts et listes) | TIP 401 (L. Hellström) | renvoyé |
| <code>{&#124;&lt;}</code> | générique | « déplacer » : lire la variable et lui retirer sa référence d'un geste (le K) ; la valeur arrive non partagée (§ 2 bis) | lot 764 | prototype |
| `{&}` | générique | le lien : l'adresse de ce que `$mot` lirait (§ 2 ter) ; jamais sur le mot de commande (`{&}exec` reste l'adverbe) | lot 764 (`tclVarRef.c`) | prototype |
| `{:}` | générique | étiquette de structure (boucle, branche de `switch`) | à part | réservé (§ 6) |
| `{?}` | générique | à trancher : mot facultatif (disparaît si la variable n'existe pas), ou conjonction « si » (§ 5 bis) | — | réservé |
| `{&&}` <code>{&#124;&#124;}</code> | générique | conjonctions entre propositions : « alors », « sinon » (§ 5 bis) | — | piste |
| `{}` | local | « type vide » : retirer le type, garder les notes | lot 764 | existant |
| `{T}` | local | lu par le contrat du receveur (§ 5) | lot 764 | existant |
| `{/nom}` | local | nomme une partie du receveur : champ, variante, paramètre | lot 764 | existant |
| `{@nom}` | local | note d'instrument (`type debug`) | lot 764 | existant |
| `{-v}` | local | option locale (caractère refusé par la grammaire des types) | lot 764 | existant |
| `{~}` `{glob}` `{%}` `{eq}` `{==}` | enregistré | sorte de motif : regexp, glob (`glob` et `%` sont synonymes), chaîne exacte, numérique (§ 2 bis, § 3) | lot 764 | prototype (`lsearch`, `switch`, procédures) |
| `{<}` `{<@}` `{<<}` | enregistré | source : chemin, canal, donnée (§ 2 bis, § 4) | — | proposé |
| `{^}` | enregistré | niveau (`levelReference`) : argument d'`uplevel`, premier mot (§ 2 bis, § 5 bis) | — | prototype (`uplevel`) |
| `{-nonewline}puts` | local, premier mot | adverbe : modifie le verbe (§ 3.8) | — | proposé |
| `{&}exec` | local, premier mot | adverbe : en arrière-plan (§ 4.2) | — | prototype |
| <code>{&#124;}</code> `{<}` `{>}` `{>>}` `{2>}` `{<<}` `{>@}`… | local, `exec` | étape de tube, redirections (§ 4) | lot 764 | prototype |
| `{<}` `{==}` `{>}`… | local, `switch` | branches de comparaison (§ 6) | — | piste |

Écartés : `{=}` (un seul mot : remplacé par `[(…)]`), le texte brut `{"}FIN` (trop de
mécanique ; l'oblique suffit), `{K}` (une lettre : entre en collision avec un type ou une
note).

**Notes** : `{{T}(notes)}`, `{(notes)}`, `{{X}()}` (un type explicite). La tête, unique, est
la préposition (ou l'adverbe sur le premier mot) ; les parenthèses portent la forêt des notes
(§ 3.6, § 3.8).

## 2 bis. Signification globale, traitement local : le registre (14 décembre)

**Trois sortes de têtes.** Le niveau (§ 1) ne suffit pas : la plupart des têtes « globales »
sont traitées localement, par la commande qui reçoit le mot, mais on veut qu'elles aient
partout le même sens.

| | qui donne le sens | qui traite le mot | exemples |
|---|---|---|---|
| préfixe du parseur | le cœur | le parseur, avant l'appel | `{*}`, `{|<}` (proposé) |
| signification enregistrée | l'interpréteur (un registre) | la commande, si elle l'admet | `{~}`, `{glob}`, `{%}`, `{eq}`, `{==}`, `{<}`, `{<@}`, `{<<}`, `{^}` |
| tête propre | la commande seule | la commande | `{T}`, `{/x}`, `{-nonewline}puts`, les préfixes du premier mot |

Les préfixes du premier mot restent des têtes propres : c'est le verbe qui les lit.

**Une signification est un type d'objet.** Une annotation d'appel choisit, pour cet appel,
la lecture du mot, c'est-à-dire le `Tcl_ObjType` vers lequel la valeur est convertie ; puis
elle est jetée, et ce qui reste est la représentation interne, un cache. La chaîne ne change
pas (EIAS) : `lsearch $L {~}^a(b|c)` compile le motif (`tclRegexpType`), et le littéral
reste compilé pour l'appel suivant. On dit souvent qu'on ne peut pas compter sur le type
interne, à cause du *shimmering* : ici on ne compte pas sur lui, on le **choisit**, mot par
mot, avec le même signe d'une commande à l'autre (les options `-regexp`, `-integer`,
`-exact` le font aujourd'hui pour tous les arguments à la fois, et chacune à sa façon).

Une entrée du registre (par interpréteur) : un signe, un type d'objet, une conversion, une
opération, un texte pour les messages et l'introspection. Une commande y **adhère** par sa
rection (« `lsearch` admet `~ glob eq ==` ») : la règle stricte ne change pas, une tête non
admise reste une erreur. Une commande C reçoit le mot déjà converti ; une procédure qui
déclare la même adhésion a les opérations (`annot match $motif $chaine`). Le registre d'un
interpréteur sûr est réglé par son maître (retirer une signification la refuse partout).

**Première vague : les motifs et les sources** (choisie par l'utilisateur).

| signe | type d'objet | lecture | aujourd'hui |
|---|---|---|---|
| `{~}` | `regexp` | motif compilé ; drapeaux en paramètres (`{~(nocase)}`, § 3.9) | `-regexp` |
| `{glob}`, `{%}` | aucun (la chaîne) | motif glob, là où ce n'est pas le défaut (`switch`) ; `%`, le signe court, partout où un motif glob est admis, et dans `exec` (§ 4.4) | `-glob` |
| `{eq}` | `string` | chaîne exacte | `-exact` |
| `{==}` | `int`, `bignum`, `double` | comparaison numérique | `-integer`, `-real` |
| `{<}` | `path` | un chemin de fichier, lu pour l'appel (le texte écrit est gardé, la résolution ne vaut que pour l'appel : rendre absolu changerait la valeur) | `-file`, `< f` |
| `{<@}` | `channel` | un canal | `<@ chan` |
| `{<<}` | aucun (la chaîne) | la donnée elle-même | `-data`, `<< texte` |

Les sources lèvent partout l'ambiguïté « donnée, fichier ou canal » (`exec`, § 4 ;
`image create -file`/`-data` ; toute commande qui lit « ce qu'on lui donne »), et pas
seulement dans `exec`. L'encodage s'y écrit en paramètre (`{<<(enc=utf-16)}`, § 3.9).

**Le niveau : `{^}`** (type `levelReference`). `uplevel` devine si son premier argument est
un niveau : `uplevel $script` échoue quand le script ressemble à un niveau (« wrong # args »
pour `q 1`, vérifié), d'où le conseil d'écrire toujours `uplevel 1 $script`. Annoté, le mot
est un niveau et rien n'est deviné : `uplevel {^}$n $script`. La même signification sert aux
procédures qui prennent un niveau (`proc monincr {nom {niveau 1}}`) et, sur le premier mot,
au préfixe `{^}set x 1` (≡ `uplevel 1 [list set x 1]`, § 5 bis), `{^(#0)}set x 1` en forme
paramétrée. (`upvar` tranche déjà par la parité de ses arguments : `upvar $nom v` avec
`nom` valant `2` lit bien la variable `2`, vérifié.)

**Recensement des types d'objets du cœur** (9.0, hors types et annotations).

* *Lectures de valeur* (la conversion ne dépend que de la chaîne, consommée pendant
  l'appel) : `regexp`, `int`, `bignum`, `double`, `boolean`, `string`, `bytearray`
  (`{bytes}` : `puts $ch {bytes}$data` sans encodage pour cet appel, au lieu de
  `-translation binary` sur tout le canal ; hors première vague), `list`, `dict`
  (`arithseries` est une liste ; `{list}`, `{dict}` sont déjà des options des
  consommateurs).
* *Lectures de nom* (la résolution dépend d'un contexte : espace de noms, cadre, répertoire) :
  `cmdName`, `nsName`, `localVarName`, `parsedVarName`, `levelReference`, `path`, `channel`,
  `encoding`, `index`, `ensembleCommand`, `methodName` (ces trois derniers : ce que lisent les
  adverbes et les options).
* *Lectures de code* : `bytecode`, `exprcode`, `substcode`, `lambdaExpr`, `procbody`,
  `assemble` (TIP 7 ; à l'appel : une commande qui accepte un script, une expression ou un
  gabarit saurait lequel elle reçoit).
* *Internes* : `dictIterator`, `instName`, `invalidReal`, `properByteArray`, `ClockFmt`,
  `StrIdxTree`, et les types de test.

**La frontière avec les types (TIP 2).** Tant que la commande consomme le mot pendant
l'appel, l'annotation suffit. Si elle le **range** pour plus tard (`after`, `trace`,
`-command`), le cache ne survit pas : il tombe au premier *shimmering* et ne porte pas le
contexte de sa résolution. Il faut alors une valeur qui porte elle-même sa lecture : un type
(TIP 2), un `verb` (TIP 7). Une phrase pour le découpage : *une annotation choisit une
lecture pour un appel ; un type est une lecture qui dure.*

**Trois commandes, trois durées (17 décembre, décidé avec l'utilisateur).** `type` (les types,
une lecture qui dure), `note` (les notes au long cours, elles voyagent avec la valeur), `mark`
(les marques d'appel, jetées après l'appel). `annot` devient `mark` : `mark` (l'adverbe),
`mark get NOM ?TABLE?`, `mark params NOM`, `mark match`, `mark meaning`, `mark admit` ; `annot`
reste un temps comme ancien nom. On lit une marque **par le nom** de la variable qui a reçu le
mot (`mark get arg`, pas `mark get $arg`) : une substitution livre le contenu, c'est ce qui rend
la marque jetable (`set y $x` ne la copie pas).

**Une liste fait des données (17 décembre, étape 3).** EDIAS (*every data is a string*) et
ECIAL (*every call is a list*) : `list`, `lappend`, `linsert`, `lreplace`, `lset` refusent une
marque d'appel (une signification enregistrée), sauf sur une cible qui est déjà un appel (valeur
`command`, tête de type) ; types, étiquettes, notes, options locales restent des données. La
preuve qui motive la règle : `set l [list lsearch {abc bcd} {~}^b]` ; `eval $l` vaut 1,
`eval "$l "` vaut -1 (même chaîne, autre comportement). Un appel se construit par `call`, dont la
chaîne (une commande) se relit par l'analyseur de commandes ; lue comme liste, `{~}^b` serait
une erreur (ELIAS, but NESIAL). Rection `any` 2 (`list`), 3 (cible en `objv[1]` : `linsert`,
`lreplace`), 4 (cible nommée : `lappend`, `lset`) ; `DataHolderAdmits`. Les formes compilées
en ligne, que la vérification avant l'appel ne voit pas (`list … {*}$args` dans une procédure qui
relaie des marques), font la même vérification dans le bytecode : `INST_LIST`,
`INST_LIST_CONCAT`, `INST_LREPLACE4` (`linsert`, `lreplace`) appellent `TclDataMarkCheck` quand
un élément est une enveloppe de mot (`TclAnyWordEnvelope` : une comparaison de pointeur par
élément). `lappend`, `lset` avec `{*}` passent par l'appel ; un mot substitué (`$a`) livre le
contenu, sans marque. Patch `liste-donnees` (`tclExecute.c`).

**Les marques déclarées (17 décembre, étape 2).** La forme « tête, puis ce qui l'accompagne
entre parenthèses » sert à la déclaration : `{{T}(marques)}nom` (typé), `{(marques)}nom` (non
typé), les adverbes sur le nom (`proc {(-vite)}p`, `proc {{int}(-vite)}p`). `TclMarksStrip`
(dans `TclCreateTypedProc`) retire les parenthèses et garde les marques en attente ;
`TclMarksApply` (dans `proc`, la commande créée) pose la rection : l'union avant l'appel, puis
chaque mot contre son paramètre (`CheckPerPos`, quand chaque position est un paramètre simple :
pas d'option, `args` en dernier). Message : « annotation {<} (file name) is not accepted by
argument "motif" of "trouve": must be ~, glob, eq or == ». `mark get NOM` lit la marque d'un
paramètre typé dans le mot d'origine (`ParamMarkFromFrame`). Écarté : `{@}{…}` pour la
procédure (peu lisible) ; l'arité (`proc nom args têtes corps`, ambiguë pour `method` et
`apply`). Patch `marques-proc` (`tclProc.c`). Puis les méthodes, constructeurs et lambdas : les marques
déclarées vivent dans la `Proc` (`markSpec`, comme `typedSig`), prises à sa création, gardées par
ses copies, rendues à sa destruction ; elles sont vérifiées à la liaison (`InitArgsAndLocals`,
`TclMarksCheckBinding`, quand le nom compte plus d'un mot : méthode, `my`, lambda, ensemble) ;
la vérification avant l'appel laisse passer l'objet (`TclOOPublicObjectCmd`, `TclOOPrivateObjectCmd`)
et `next`. Une lambda ou une méthode sans déclaration refuse les marques, comme une procédure
(t143 : les lambdas qui relaient une étiquette la déclarent, `{(/cote,/nom)}v`). Patch
`marques-methodes` (`tclInt.h`, `tclProc.c`). Reste : signature à options (union seulement) ;
`mark get` d'un paramètre typé d'un constructeur (le nom compte trois mots).

**L'arbre des marques (17 décembre, étape 5).** Une marque peut porter des paramètres ; la
déclaration dit lesquels, sous la marque : `{{string}(<<.(~,eq,%), <)}f` admet `{<<}`,
`{<<(~)}`, `{<<(eq)}`, `{<<(%)}` et `{<}` (paramètres libres : c'est la commande qui les lit,
`{<(enc=utf-8)}`). À l'appel, l'arbre s'écrit comme une marque qualifiée (§ 3.9) :
`P {<<(%)}file*` ; `mark get f` rend `<<(%)`. Un paramètre non déclaré est refusé : « annotation
{<<(glob)} is not accepted by argument "f" of "P": {<<} admits ~, eq or % ». La forme
`{{<<}%}` (une tête dans la tête) reste refusée par le message qui donne la forme qualifiée.
Le sous-arbre est gardé dans la déclaration (`nom#sub#<<`) et vérifié dans `CheckPerPos`
(`CheckSubMarks`), pour une procédure, une méthode ou une lambda.

**Le `dict` variadique (17 décembre, étape 4).** `{dict.T}args` : des paires (`sig->restDict`,
nombre impair refusé), liées en `dict<T>`. Dans la déclaration, `keys.(…)` et `values.(…)`
(l'arbre des marques, un niveau) : `nom#keys`, `nom#values`, vérifiées par parité dans
`CheckPerPos` (« … by argument "args" (key) of "sw" ») ; `dict for {k v} $args` garde la marque
de la clé (`mark get k`). Reste : une méthode ou une lambda vérifie l'union, pas la parité.

**Prototype (14 décembre).** Le registre : une table des significations (signe, famille,
type d'objet, texte) et, par interpréteur, les signes désactivés. `annot meaning` (liste,
description), `annot meaning disable|enable SIGNE ?ENFANT?` (refusé depuis un interpréteur
sûr : son maître le règle). La rection nomme une signification non admise (« annotation {~}
(regular expression) is not accepted by "puts" ») et refuse partout un signe désactivé.
`TclMeaningMatch` compare selon `~`, `glob`, `eq`, `==` ; adhérents : `lsearch` (`{glob}`
ajouté), `switch` (chaque branche choisit sa sorte : `{~}^a {…} {glob}b* {…}`, `{eq}default`
est la chaîne ; `-matchvar` avec `{~}`), les procédures (`annot admit P {~ glob eq ==}`,
`annot match ?-nocase? VAR CHAINE`), `uplevel` (`{^}$n` est un niveau, « bad level »
sinon ; `{--}$script` est le script : le cas que le cœur note « requires a TIP since
currently a single argument is interpreted as a level »). Les sources `<`, `<@`, `<<` sont
enregistrées ; `exec` les régit déjà. Patch `significations` (`tclCmdIL.c`, `tclCmdMZ.c`,
`tclProc.c`). Deuxième adhérent des sources (idée de l'utilisateur) : `puts {<}$f` (le contenu
du fichier), `puts {<@}$canal` (le reste du canal, laissé ouvert), `puts {<<}$t` (le texte) ;
copie par blocs de 64 Ki caractères, sans valeur intermédiaire ; `{<(enc=E)}` (`binary` :
octets bruts) ; le saut de ligne final suit la règle de `puts`. Patch `puts-sources`
(`tclIOCmd.c`). C'est la levée de l'ambiguïté « donnée, fichier ou canal » hors d'`exec`.
Puis (idée de l'utilisateur : `puts {>}dest {<}file1 {<}file2`) : les destinations `{>}`,
`{>>}`, `{>@}` (famille « destination » du registre, le vocabulaire d'`exec`), **n'importe
où** dans les mots ; tous les autres sont des données, écrites bout à bout, puis le saut de
ligne (règle de `puts` gardée, même si elle est un peu fâcheuse pour une copie ; un adverbe
abrégé `{-no}` est à voir). Sans destination annotée, la règle habituelle (un premier mot
ordinaire de deux ou plus est le canal). Plusieurs données seulement si une tête le dit :
`puts a b c` garde son erreur. C'est le cas d'école du § 1 bis : la position ne disait ce
qu'est chaque mot qu'avec une arité fixe ; les têtes le disent mot par mot, et l'arité
s'ouvre sans ambiguïté. Patch `puts-destinations` (`tclIOCmd.c`).
*Lire un sens dans la représentation interne : non.* (question de l'utilisateur : « bonjour »,
sans représentation `channel`, est-il nécessairement une donnée ?) L'annotation **choisit**
la représentation ; on ne **lit** pas un sens dans la représentation. Un vrai canal n'a pas
forcément le type `channel` (`open` rend une chaîne ; le cache tombe au premier
*shimmering*), et `puts $ch x` ne vaudrait plus `puts [string trim $ch] x` (EIAS). Chercher
par le nom (« est-ce un canal ouvert ? ») respecterait EIAS mais ferait décider la donnée
(`puts "stdout" {<}$f`), le défaut reproché aux redirections d'`exec`. La règle reste
positionnelle, l'échec est sûr, et le message indique la correction : « can not find channel
named "bonjour ": for data, write {<<}"bonjour " (or give the destination: {>@}stdout) ».
Patch `puts-message` (`tclIOCmd.c`).

**`{|<}` : mettre à 0 la référence de la variable.** Un préfixe du parseur (`PREFIX_MOVE`,
jeton public `TCL_TOKEN_MOVE`) : devant une substitution de variable seule, sinon erreur
d'analyse (« {|<} must be followed by a variable substitution »). Compilé en
`::tcl::move NOM ?INDICE?`, évalué directement par `TclSubstTokens` : `TclMoveVar` lit la
valeur et met la variable à la valeur vide (elle existe toujours ; une trace d'écriture se
déclenche comme pour `set x {}`). La valeur n'a plus que la référence de l'appel :
`lreplace` sur un million d'éléments, 1,8 ms → 2,4 µs ; le compte de références lu par
`tcl::unsupported::representation` baisse de un. Le « K » (`$L[set L {}]`) marchait par
accident (la concaténation avec une chaîne vide rend l'objet) ; `{|<}` l'écrit. Rapport avec
`Tcl_BounceRefCount` (9.0) : même sujet, sens inverse — `Bounce` libère en C un temporaire
que personne n'a retenu (nettoyage) ; `{|<}` retire la référence d'une variable à une valeur
retenue, pour qu'elle arrive non partagée (partage), et donne au script un contrôle que seul
le C avait. Patch `deplacer` (`tcl.h`, `tclParse.c`, `tclCompile.c`, `tclTest.c`). Limite :
`{|<}` n'existe pas dans la grammaire d'`expr`.

## 2 ter. Le lien : `{&}` (17 décembre)

**Le besoin.** Un lien `var` est transparent : `$P(cell.next)` lit la cellule visée, et
`set P(cell.next) v` écrit dans la cellule visée. Il manquait la lecture et la réécriture du lien
lui-même (le pointeur), sans lesquelles une liste à pointeurs passe par `lindex`/`lset` et des
positions.

**La règle.** `{&}MOT` est l'adresse de ce que `$MOT` lirait : `{&}x` le lien vers x (`var.T`
si x est typée, `var` sinon ; `frame:N:x` pour une locale), `{&}A(k)` vers un élément de
tableau, `{&}P(c.next)` le lien rangé dans `next` sans le suivre (les liens du début du chemin
sont suivis, comme par `$P(c)`), `{&}$n` vers la variable dont le nom est dans n (`$$n`).
`{&}P(c.data)` est une erreur : aucune variable ne tient cette valeur. Un préfixe du parseur,
comme `{|<}` : une substitution d'un autre genre, compilée en `::tcl::link MOT`. Comme `{|<}`,
jamais sur le mot de commande : là, `{&}` reste l'annotation de la commande (`{&}exec`) ; dans `call`, qui
reçoit le mot de commande en argument, l'adverbe s'écrit `"&"exec`.

**Écrire.** Un lien rangé dans un champ lien le rattache (`set P(c.next) {&}X`, ou un `$q` qui
a gardé son type) : la case reçoit le nom, rien n'est écrit à travers ; la cible doit tenir une
valeur du type de la case (ou ne pas exister encore). Toute autre valeur s'écrit à travers,
comme avant. Une chaîne nue de la forme d'un lien (`::B`, `frame:2:x`) est refusée : « value
"::B" looks like a link: write {&}… to rebind "next", or type cast it to store it in the
target » ; le cas d'un lien qui a perdu son type ne passe donc jamais en silence.

**Par référence.** `incr2 {&}compteur` pour `proc incr2 {{var.int}x} {incr x 2}` : la même
règle donne le passage par référence sans `upvar` (point 6 du § 0).

Réalisation : patch `lien` (`tcl.h` : `TCL_TOKEN_LINK` ; `tclParse.c` : `PREFIX_LINK` ;
`tclCompile.c`, `TclSubstTokens` ; `tclTest.c` ; `parse.test` 30.1 à 30.3) ; `TclLinkWord`
(`tclTypeAlgebraic.c`) ; le rattachement dans `SetIn` (`tclTypePath.c`). Tests t196 ; exemple
`exemples/linklist/pointeurs.tcl` (arène par liste, `insertAfter` et `removeAfter` en temps
constant).

## 3. Cas 1 — les motifs : l'annotation-option

### 3.1 Le sens

| Annotation | Comparaison |
|---|---|
| (aucune) | glob, le défaut actuel |
| `{~}` | expression régulière (`(?i)` pour la casse) |
| `{eq}` | chaîne exacte |
| `{==}` | numérique (la comparaison entière de `switch`, étendue) |

Commandes visées : `lsearch`, `switch`, `string match`, `dict keys|values|filter`,
`array names`, `info commands|procs|vars|globals|locals`, `namespace children`…

```tcl
lsearch $L {~}^a[0-9]+$
dict keys $d {~}^(nom|prenom)$
switch $x { {~}^[0-9]+$ {…}  *.txt {…}  {eq}* {…} }
```

* **Arité constante** : le mot du motif porte l'option. On l'ajoute à toutes les commandes
  à motif sans leur inventer d'options. Un `switch` mélange les sortes.
* Conflit avec une option (`lsearch -exact … {~}x`) : erreur (« pattern kind given twice »).
* Motif littéral : compilé tôt (erreur de syntaxe de la regexp à la compilation) ; `switch`
  et `string match` compilés voient l'annotation et produisent la bonne instruction.

### 3.2 Une préposition que le verbe ne régit pas

Comme une option inconnue : **erreur, avant l'exécution**. `lsort {~}x` →
`lsort: unknown annotation "~": must be …` ; `file delete {~}*.c` n'efface rien. Chaque
commande déclare sa **rection** — les prépositions et adverbes qu'elle admet (§ 3.8) ; le
cœur refuse les autres au moment de l'appel. Le contrôle est possible parce que seule la
syntaxe livre une préposition : une enveloppe de mot présente dans `objv` a forcément été
écrite pour cet appel. Coût nul sans annotation. Sans risque de compatibilité (écritures
nouvelles) ; vaut aussi pour `{-v}`. Raison : sans cette règle, une commande qui ne connaît
pas `{~}` ferait un glob et rendrait un résultat faux sans rien dire.

### 3.3 Les procédures : la lecture dans le corps

Une préposition peut se trouver sur n'importe quel argument : la procédure la lit quand
elle en a besoin, **par le nom** du paramètre (`$motif` est un pronom, il ne la porte pas) :

```tcl
proc chercher {motif liste} {
    switch -- [annot motif] { ~ {…} eq {…} {} {…} }
    lsearch $motif $liste             ;# motif nu : rien ne passe en fraude
}
proc P args {
    foreach e $args {                 ;# args : une liste de mots, prépositions gardées
        if {[annot e] eq "~"} {…} else {…}
    }
    lsearch {*}$args                  ;# relais explicite : la citation
}
```

* `annot NOM` : la préposition de l'actant rangé dans `NOM` (vide s'il n'y en a pas,
  ou `{--}`) ; `annot NOM TABLE` : la même, vérifiée comme une option contre ce que cet
  argument admet (`annot liste {}` : aucune) — « unknown annotation "~" on liste: it
  accepts none » ; `annot` sans argument : l'adverbe de l'appel de la procédure (§ 3.8).
  Une tête qualifiée (§ 3.9) : `annot NOM` rend le texte complet (`<<(enc=utf-8)`),
  `annot NOM TABLE` vérifie et rend le noyau (`<<`), `annot NOM -params` ses paramètres
  (un dict ; un drapeau nu vaut `""`).
* Pas de rection par place : la rection du verbe est globale ; une préposition admise
  par le verbe mais écrite sur un autre argument est sans effet (vérifié : ni copie, ni
  conversion, ni trace après l'appel), et la commande la rapporte si elle le veut, comme
  une option illégale. Le manuel de la commande dit quelle annotation vaut pour quel
  argument.
* Tête ou note : ce qui appartient à la phrase (« chercher ce motif-ci en regexp ») est
  une tête de mot, qui ne voyage pas ; ce qui appartient à la valeur est une note, qui
  la suit (elle passe `set`, les arguments, `return`, les listes et dicts, et même
  `string cat`, `format`, `regsub` sans changement — l'objet d'origine rendu — mais pas
  un calcul neuf ni un fichier).
* Relayer, c'est réécrire la préposition : `lsearch "[annot motif]"$motif $L` (§ 3.7), ou
  citer : `{*}$args`.
* Pas de déclaration par paramètre. La rection d'une procédure (ce qu'elle admet) est une
  question ouverte (§ 3.8).

### 3.4 La préposition ne voyage pas ; le type, si

`{~}` est une préposition : elle appartient à l'appel ; elle ne traverse ni une variable ni
une procédure, sauf relais explicite (§ 3.3). Un motif qu'on range et qu'on passe est une
**valeur typée** : `{{regexp}()}^a`, que `lsearch` reconnaît d'où qu'elle vienne. Les deux
coexistent ; c'est la frontière TIP 1 / TIP 2. Le type `regexp` (et une contrainte de
chaîne par expression régulière, `string(~…)`) : plus tard, TIP 2.

### 3.5 Questions encore ouvertes

* La rection d'une procédure (§ 3.8).
* `annot` : son nom, et s'il rend aussi les notes et le type (un « déballage » en plusieurs
  variables).

### 3.6 Préposition ou note : la tête et les sections

* **Sens.** Une préposition s'adresse au verbe, dans cet appel ; elle dit comment prendre
  l'actant ; régie par le verbe, elle ne voyage pas. Une note (un adjectif) est une
  propriété de la valeur ; elle voyage ; personne n'est tenu de la lire. (Le type :
  interprété par le contrat, il devient une propriété vérifiée et unique.)
* **Syntaxe.** `{{tête}(notes)}mot`, `{(notes)}mot` : la **tête**, unique, est la
  préposition, avec ses paramètres s'il y en a (`<<(enc=utf-8)`, § 3.9), ou le type lu par
  le contrat ; les **parenthèses** portent la forêt des notes (13 décembre). Les
  accolades autour de la tête séparent les deux sens des parenthèses : `{int(u,8)}` une
  famille, `{{int}(u=kg)}` un `int` noté. Une note d'instrument est une racine `@`, en
  arbre (`{(@capteur.(trace,step))}`), `{@nom}` en reste l'abréviation. Paramètres et notes ne se confondent pas :
  les uns qualifient la tête le temps de l'appel, les autres voyagent avec la valeur.
* **Règle stricte.** Une tête que le verbe ne régit pas est une erreur
  (« unknown annotation »), y compris un nom inconnu ; une note écrite comme une tête
  aussi (`{b=1}5`). Une note s'écrit entre parenthèses, `{(zz)}5`, ou par commande,
  `[note set zz 5]`.

### 3.7 L'annotation substituée : `"…"mot`

En Tcl, `"abc"x` est une erreur (« extra characters after close-quote ») : seconde zone
libre. Comme dans Tcl, les accolades gardent le texte, les guillemets substituent :

```tcl
set y "$unite{}"$x          ;# le type vient d'une variable
set v "{}couleur=$c"$x      ;# une note à valeur substituée
lsearch $L "$sorte"$motif   ;# relayer une option déballée
cherche "[annot motif]"$motif $L   ;# relayer la préposition reçue
```

* La tête est connue à l'exécution seulement ; elle suit ensuite les mêmes règles que
  `{X}` (rection, règle stricte, étiquettes, sections, notes).
* Le mot suivant suit les règles d'un mot à préfixe : pas de second préfixe
  (`{~}"eq"x`, `"q"{*}x` restent des erreurs), pas de `]})=<>!&|?,;~%` juste après
  (`"q"=x` reste l'erreur classique).
* `""x` n'est pas une tête (l'annotation vide s'écrit `{}x`) : il reste une erreur.
  Une tête substituée vide (`"[annot motif]"` sans préposition reçue) ne pose rien.
* `subst` et l'intérieur d'une chaîne ne sont pas concernés : seule une tête de mot l'est.
* Remplace `annotate $T $v` et `[::tcl::annotate …]` dans la plupart des usages ; permettra
  de retirer l'exception v18j (`=$nom`, `=[script]` substitués dans un préfixe entre
  accolades). Préciser dans la TIP que `"a"b` ne concatène pas (contrairement au shell).

*Réalisation* (patch `annot-guillemets`) : après une chaîne entre guillemets,
`Tcl_ParseCommand` demande à `QuotedPrefix` si une valeur suit (le même test que
`ParsePrefixKind`, `PrefixFollows`) ; si oui, un jeton `TCL_TOKEN_ANNOT` est inséré devant
les jetons de la chaîne, avec `numComponents` = leur nombre (une tête entre accolades en a
zéro). Les lecteurs du jeton sautent ces composantes : la compilation pousse la tête
substituée puis appelle `::tcl::annotate` ; `TclSubstTokens` fait de même ; les
compilations en ligne de `set`, `foreach`, `lmap`, `dict for` laissent un tel mot à
l'exécution. Les 9 tests du cœur qui attendaient l'erreur après un guillemet écrivent
`"q"=x` (comme `{q}=x` pour les accolades). Test : t176.

### 3.8 La grammaire de l'appel

Une commande se lit comme une phrase. Le **verbe** est la commande ; il régit ses
**actants**.

| Grammaire | Tcl | Propriété |
|---|---|---|
| verbe, et sa **rection** | la commande, et les prépositions et adverbes qu'elle admet | décide de ce qui est correct |
| **adverbe** | le préfixe du premier mot : `{-nonewline}puts a b c` | modifie le verbe, dans cet appel |
| **préposition** | le préfixe d'un mot : `{~}`, `{eq}`, `{>}`, `{int}` (« en tant qu'entier ») | introduit l'actant, dans cet appel |
| **substantif**, son genre | la valeur et son type (`typé(V)`) | ce dont on parle |
| **adjectifs** | les notes | qualifient la valeur, la suivent partout |
| **pronom** | une substitution : `$e`, `[f]` | reprend le nom et ses adjectifs, **sans** la préposition |
| **citation** | `{*}`, l'évaluation d'une liste | répète les mots tels quels, prépositions comprises |

« Je pense *à* Paul » → « j'*y* pense » : le pronom ne porte pas la préposition ; c'est la
nouvelle phrase qui la remet si son verbe la régit.

**Deux enveloppes.** La préposition (ou l'adverbe) et les notes ne sont pas de même nature,
et deux types d'objet les portent :

| | enveloppe de **mot** | enveloppe de **notes** |
|---|---|---|
| créée par | le préfixe : `{X}valeur`, `"…"valeur` | ce qui rend des notes persistantes (`note set`, un rangement) |
| contient | le texte du préfixe, brut, lu par le verbe selon sa rection et son contrat | des notes résolues |
| s'adresse à | la commande qui reçoit le mot | personne : elle décrit la valeur |
| partage | jamais entre deux appels ; le contenu, lui, se partage | partagée avec la valeur |

Ordre : mot(notes(typé(V))), l'enveloppe de mot toujours à l'extérieur.

**La livraison.** *Une substitution livre le contenu ; seule la syntaxe livre l'enveloppe de
mot* (le préfixe écrit sur le mot, `{*}`, l'évaluation d'une liste). Les enveloppes de notes
passent partout. Ce que fait chaque verbe de l'enveloppe de mot qu'il reçoit :

* **il la lit** (`lsearch`, une procédure par `annot`) — le résultat est neuf ;
* **il range** (`set`, `dict set`, `lset`) — il convertit : la préposition tombe, un type en
  attente est résolu par le contrat (`set x {int}5`), les notes deviennent une enveloppe de
  notes ;
* **il garde des mots** (`list`, `args`) — l'enveloppe reste : une liste de mots reste une
  liste de mots, que `{*}` ou `eval` livreront ;
* **il l'ignore** (`puts {zz}5`) — rien.

`[list set {int}b 0]` garde donc son `{int}`, et `eval` (ou la variante `/l` du script
structuré) déclare `b`. `set m {~}^a` range `^a` ; `lsearch $m $L` fait un glob.

**L'adverbe.** `{-nonewline}puts $s` : l'arité ne change pas, et `$s` qui commence par un
tiret ne gêne plus. La résolution du nom se fait sur le **contenu** du premier mot (le
littéral garde son cache `cmdName`). Les préfixes génériques du premier mot (`{!}`, `{^}`,
`{::ns}`, `{->}`, § 5 bis) agissent sur l'appel et sont traités avant la résolution ; tout
autre préfixe du premier mot est un adverbe, livré au verbe. Dans un ensemble,
l'adverbe va sur le dernier mot du nom, celui qui nomme le verbe :
`dict "-default=$v"get $D k0 k1` (§ 6 bis, point 4).

**Côté C.**

```tcl
int Tcl_GetAnnotationFromObj(Tcl_Interp *interp, Tcl_Obj *objPtr,
        const char *const *table, const char *msg, int flags, int *indexPtr);
        /* *indexPtr = -1 : pas de préposition ; une préposition hors table : erreur
         * « unknown annotation "x": must be ~, eq or == » */
Tcl_Obj *Tcl_GetLocalAnnotation(Tcl_Obj *objPtr);   /* le texte brut (paramètres) */
int Tcl_SetCommandAnnotations(Tcl_Interp *interp, Tcl_Command cmd,
        const char *const *prepositions, const char *const *adverbs);
```

Calquée sur `Tcl_GetIndexFromObj` :

```tcl
static const char *const annots[] = {"~", "eq", "==", NULL};
enum { A_RE, A_EQ, A_NUM };
int a;

if (Tcl_GetAnnotationFromObj(interp, objv[objc-1], annots, "annotation", 0, &a)
        != TCL_OK) {
    return TCL_ERROR;
}
```

La même fonction lit l'adverbe sur `objv[0]`. La rection déclarée par
`Tcl_SetCommandAnnotations` sert au refus avant l'appel (§ 3.2), au message, à
l'introspection et à la complétion. Une commande qui range `objv[i]` passe par les
fonctions de stockage, qui convertissent.

**Coût, mesuré.** Le test d'une substitution — l'objet est-il une enveloppe de mot ? — est
une comparaison de pointeur au chargement d'une variable et au résultat d'une substitution
de commande. Mesuré en instructions (cachegrind, démarrage retiré) avec un seul type à
comparer : +0,2 % à +0,6 % (appels récursifs +0,40 %, appels de procédure +0,62 %,
chaînes +0,19 %). La version qui teste les deux enveloppes coûte le double : seule
l'enveloppe de mot est à tester.

**Pourquoi une règle sur les données.** On pourrait chercher l'appel destinataire dans
l'arbre des appels (un numéro de nœud tenu par `TclNREvalObjv`, un tampon sur l'enveloppe) ;
mais ce serait un contexte implicite de plus dans l'interpréteur, avec ses exceptions
(relais d'ensembles et d'alias à marquer, coroutines, commandes compilées en ligne,
méthodes TclOO). C'est la difficulté qu'a rencontrée tclquadcode avec les callframes :
des commandes C qui touchent implicitement le cadre de l'appelant (`regexp` et ses
variables de correspondance) empêchent l'analyse et l'inlining. La règle de livraison est
une fonction pure de la valeur : un compilateur la modélise sans peine.

**Ce qui disparaît.** Pour les annotations locales et les notes : le registre des
annotations fraîches, `INST_ANNOT_MARK`/`EXPIRE`, l'expiration sur place, le partage des
notes entre fraîches et expirées. « Frais » devient le type « mot » ; « expiré » devient le
type « notes », ou la disparition.

**Réalisation (10 décembre).** Toutes les têtes simples d'un mot écrit — préposition,
type en attente, nom inconnu — font une enveloppe de mot (`tclWordObjType`) ; seul le verbe
dit ce qu'est la tête. Restent des données, posées tout de suite : les notes (`{(n)}`,
`{{X}()}`, `{{X}(n)}`), la marque vide `{}`, `{@instrument}`. La tête d'un mot garde en
représentation interne la pile que l'ancien code faisait (le texte brut d'un littéral, ou
la tête au-dessus des types et notes d'une valeur substituée) : les lecteurs (contrats de
`set`, liaison des procédures typées, `type`, `apply`, constructeurs) la lisent sans
changement ; le pronom rend la valeur d'origine.

* Livraison par substitution : chargements du bytecode, retour d'appel, `lindex` compilé,
  `TclSubstTokens`.
* Rection, vérifiée dans `EvalObjvCore` (seulement s'il existe des enveloppes de mot) :
  tout admis pour `set` (qui range ou applique son contrat ; `set x {zz}5` : « write {(zz)}
  for a note »), les gardiens de mots (`list`, `lappend`, `linsert`, `lreplace`, `lset`),
  les définisseurs (`proc`, `apply`, `method`, `constructor`, `forward`), `foreach`, `lmap`,
  `return`, `type`, `note`, `annotate`, `annot`, et les procédures typées (leur signature
  lit) ; `lsearch` : `~ eq ==` ; `puts` : l'adverbe `-nonewline` ; tout le reste : aucune.
  `annot admit CMD PRÉPOSITIONS ?ADVERBES?` (provisoire) ouvre la rection d'une procédure.
* Pas de compilation en ligne avec un mot à tête (sauf `set`).
* Plus d'expiration pour les mots écrits : ni têtes (étiquettes `{/v}` comprises : choix
  de variante, champ nommé, argument nommé, retour, éléments d'une liste typée), ni
  sections. `set x {~}v` range le contenu ; `set {S}v {/i}5` laisse l'étiquette au
  contrat. Une procédure non typée refuse une étiquette ; pour la relayer :
  `"[annot s]"$s` (§ 3.7).
  Plus de registre, plus de marque : `INST_ANNOT_MARK`/`EXPIRE`, `::tcl::annotmark`,
  `::tcl::annotexpire` et la marque de `TclEvalEx` et du bytecode sont retirés (patch
  `sans-expiration`). `annotate X $v` ≡ `{X}$v` : une enveloppe de mot qui passe le retour
  d'appel une fois et va au verbe qui reçoit le mot ; plusieurs textes : des données. Ce
  qu'un constructeur laisse non lu est changé en note sur place, au point final (le
  retour typé), par `TclAnnotExpire` — une expiration immédiate, plus différée. Le retour
  étiqueté sous `eval`, `uplevel`, `switch -matchvar` (`TclAnnotReturnLabel`) reste.
  Gain : jusqu'à −2,4 % d'instructions (appels récursifs, appels de procédure).
* Les trois enveloppes (annotation, type, mot) sont contiguës : `TCL_ANNOT_P` et
  `TclIsAnnotated` sont un test d'intervalle.
* Coût mesuré (instructions, cachegrind, démarrage retiré) : −0,6 % à +0,4 % selon le banc
  (appels de procédure +0,39 %) — le test d'intervalle compense le test de substitution
  et le contrôle de l'appel.
* Tests : t173 ; t45, t46, t47, t48, t49, t55, t73, t82, t83, t92, t93, t94, t108, t110,
  t143, t146 adaptés (une note s'écrit `{(n)}`, une vue de type `type cast`, ou la nouvelle erreur
  enregistrée là où le test porte sur la propagation).

Limites :

* les autres instructions compilées qui rendent un élément (`dict get`, `lrange`…) ne
  défont pas encore l'enveloppe ;
* les ensembles ne transmettent pas encore l'adverbe au verbe final ;
* l'API publique prototype (`tclAnnot.h`) a déjà `Tcl_GetAnnotationFromObj` (la racine
  unique de la forêt, `Tcl_GetIndexFromObj`) : à fusionner avec `TclGetAnnotationFromObj`
  et la rection ; la commande de test `testannotation` est admise par son nom.

**Questions ouvertes.**

1. La rection d'une procédure : aucune préposition par défaut (règle stricte, les notes
   passant toujours), et une déclaration au niveau de la procédure pour en ouvrir — une
   clause à côté des arguments, ou `annot accept ~ eq ==` en tête du corps ?
2. La forme chaîne d'une liste de mots : `lsearch {~}^a`, préfixe compris (comme le script
   structuré), pour que `eval` d'une liste passée par sa chaîne ne le perde pas.
3. `lappend`, `dict create` : gardiens de mots ou rangements ?
4. Plusieurs adverbes : une liste dans la tête (`{-nonewline,-x}puts`) ; combiner un
   préfixe générique et un adverbe sur le même mot.
5. Les accesseurs de liste et l'interface V3 (`contentProc`) à travers la troisième couche.

### 3.9 Les têtes qualifiées : `{X(params)}mot`

Une préposition peut avoir besoin d'un complément : l'encodage d'un `<<`, la machine d'une
étape, la règle de citation d'une étape. Elle le prend comme une famille de types prend
ses paramètres (`int(u,8)`, `elf(2)`) :

```tcl
exec prog {<<(enc=utf-8)}$texte
exec prog {<<(binary)}$octets {>@(binary)}result
{|(&)}prog …                    ;# l'arrière-plan sur une étape en tête (§ 4.2)
```

* **Le noyau** est le texte qui précède la parenthèse (`<<`) ; le verbe le régit (la
  rection). **Les paramètres**, entre parenthèses, c'est la commande qui les lit et les
  vérifie, selon sa grammaire, comme une option : pour `exec`, `clé=valeur` et des
  drapeaux nus, séparés par des virgules (`{<<(enc=utf-8,nl=lf)}`). Ils ne voyagent pas :
  ils appartiennent à l'appel.
* **Pas de collision.** Une préposition n'est jamais un type (le verbe la régit) ; un
  texte de type avec des parenthèses est une famille, lue par la grammaire des types. Le
  receveur dit lequel des deux il attend : la place dans l'appel donne le sens, comme
  `set Nom Nom` lit un nom de variable puis une valeur.
* Une commande C qui ne lit pas de paramètres les refuse (règle stricte) :
  `lsearch {~(nocase)}^a $L` → « unknown parameter "nocase" on {~}: it accepts none ».
  `TclGetAnnotationFromObj` les refuse sauf avec le drapeau `TCL_ANNOT_PARAMS` (`exec`
  l'a). Une procédure les lit par `annot NOM -params` ; `annot NOM TABLE` ne vérifie que
  le noyau.
* La forme substituée (§ 3.7) : `"<<(enc=$e)"$texte`.
* **Les paramètres ne sont pas des notes.** Les notes sont une forêt qui voyage avec la
  valeur (`{(u=kg)}5`, § 3.6) ; les paramètres d'une préposition s'apparentent aux
  paramètres d'une famille : ils qualifient la tête, le temps de l'appel.
* En C : `TclGetAnnotationFromObj` compare le noyau ; `TclGetAnnotationParams` rend les
  paramètres (un dict) ; `TclWordHeadCore` le noyau.

*Réalisation* : `tclAnnotObj.c` (`HeadParen`, `HeadCore`, `QualifiedHead`), patch
`tetes-famille` (tests exec-23.25 à 23.36, 23.47), t178. Une tête n'est jamais à la fois
préposition et type : c'est le receveur qui dit ce qu'il attend. Le noyau peut être un
signe ou un mot (`{eq(nocase)}`) ; à la création du mot, un texte de type ou une famille
déclarée (`elf(2)`, `int(u,8)`, `list(3)`) reste un type entier. Ailleurs, le noyau ne
sert qu'à comparer une tête à une table de rection, où un texte de type échoue de toute
façon (`exec echo {int(u,8)}x` : « unknown annotation »). La forme
retirée `{{<<}enc=utf-8}` est refusée avec un message qui donne la nouvelle. Écarté : la
tête portée par la tête, `{{X}p}` (doubles accolades, couches imbriquées
`{{{<<}enc=utf-8}nl=lf}`, et une collision quand le noyau est un type : `{{int}a}` est
déjà un produit anonyme de champ `a`).

**Les représentations : une décoration du type.** Une disposition change la façon dont le
moteur lit la mémoire, pas le type : vue d'en haut, c'est la même liste (même chaîne,
mêmes éléments, `type eq` égal à `list.T`). Elle s'écrit comme un paramètre de famille,
après la taille s'il y en a une :

```tcl
set {list(soa).point}P …
set {list($n,aosoa(512)).point}Q …
```

| Disposition | Une colonne (`$P(*.a)`, `type map` sur un champ) | Un élément (`lindex $P 3`) |
|---|---|---|
| `aos` (aujourd'hui) | une vue à pas ; le moteur regroupe chaque bloc de 256 dans un petit tableau avant d'évaluer | un bloc contigu |
| `soa` | contiguë : lue telle quelle | reconstituée champ par champ |
| `aosoa(B)` | contiguë dans chaque bloc de B (256 par défaut, la taille des blocs du moteur) | un bloc, puis un décalage |

* Les noms de disposition (`aos`, `soa`, `aosoa`) sont **réservés** : ils ne peuvent pas
  être des noms de types. Sans cela, `list(aosoa(512))` se lirait comme un type préfixe
  (`list(int(u,16)).int` : une longueur écrite en tête sur 16 bits), et le sens
  changerait avec une déclaration ailleurs.
* C'est une **décoration**, comme celles d'un type binaire (`binBase` : le type sans ses
  décorations) : `list($n,soa).point` est égal à `list($n).point` ; passer d'une
  disposition à l'autre est une recopie, pas une conversion.
* Règle stricte : une disposition n'a de sens que pour des éléments à cases (des produits
  de scalaires) ; ailleurs c'est une erreur (sur `list.int` les trois coïncident).
* Relève de la TIP 3 (représentations) ; non fait.

## 4. Cas 2 — `exec` : rendre explicite ce qui est deviné

*La TIP montre que la possibilité existe et esquisse les outils ; l'implantation complète est
l'affaire d'une TIP à part (« exec à exécuteurs »). Un exemple de bout en bout prouvera que
c'est faisable.*

### 4.1 Les défauts actuels

`exec` lit sa syntaxe dans les données : un argument `|`, `<…`, `>…`, `2>…`, un `&` final sont
des redirections (impossible de passer `>` à un programme ; piège avec des arguments venus de
variables). Un long tube demande des `\` et ne se commente pas. Toute écriture sur stderr fait
échouer. Pas de redirection au milieu d'un tube.

**La citation sous Windows : un cas d'école de la métadonnée.** Windows ne transmet pas un
tableau d'arguments mais une seule ligne de commande, que chaque programme redécoupe selon
ses propres règles : celles de la bibliothèque C de Microsoft pour la plupart, d'autres pour
certains, celles de cmd.exe pour les `.bat` et `.cmd` (`&`, `|`, `<`, `>`, `^`, `%` actifs ;
d'où l'injection « BatBadBut », 2024). Aucune règle ne convient à tous les programmes : le
noyau a choisi « ce qui marche dans la plupart des cas », et l'a fait évoluer (le manuel
d'`exec` : 8.6.10 ajoute la citation de `%`, 8.6.14 la retire, les variables
d'environnement étant jugées plus utiles que dangereuses). Une heuristique décidée a priori
ne peut pas trancher des contradictions insolubles. En lecture stricte (§ 4.3 bis), une
liste d'arguments Tcl reste une liste : `exec` choisit la règle selon le programme (celle
de la bibliothèque C de Microsoft pour un `.exe`, celle de `cmd.exe` pour un `.bat` ou un
`.cmd`), et le développeur dit, argument par argument, ce que Tcl ne peut pas deviner
(`{%%}NOM`, `{"}mot`, `{-raw}texte`).

(Anciennes demandes du même ordre : une option `-noquote`, proposée sur le wiki.)

### 4.2 La forme : `{|}` en tête de chaque étape

```tcl
set top [exec cut "-d " -f1 access.log \
         {|}sort \
         {|}uniq -c \
         {|}sort -rn {>}top.txt]
```

* `exec` garde son nom. Une étape va d'un `{|}` au suivant (`{|}` sur le premier programme
  est permis) ; ses autres mots sont des arguments **littéraux**.
* **Lecture stricte** : un seul mot à tête suffit, et les têtes deviennent la seule
  syntaxe de toute la commande. `>`, `<x`, `|`, `2>@1` et un `&` final sont alors des
  arguments ; une valeur substituée (`$v` qui vaut `>`) reste une donnée ; un mot à tête
  n'est jamais une option d'`exec` (`exec {--}-prog`). Sans tête, l'ancienne syntaxe ne
  change pas ; les options (`-keepnewline`, `-ignorestderr`) se mêlent aux deux.
* Une erreur de syntaxe (redirection en double, `{|&}` sans étape avant, pas de programme)
  est vue avant d'ouvrir quoi que ce soit : aucun fichier créé.
* **Arrière-plan : l'adverbe `{&}exec`** (§ 3.8). « Exécuter en arrière-plan » modifie le
  verbe : la tête va sur le premier mot, où elle appartient à l'appel, au lieu d'un `&`
  final qu'il faut deviner dans les données. `{&}exec cut … {|}sort {>}f` rend la liste
  des pid, comme `exec … &`. Les deux syntaxes l'acceptent ; le `&` final reste lu par
  l'ancienne (compatibilité), jamais par la stricte. En arrière-plan il n'y a pas de
  résultat : `{>@}result`, `{2>@}result`, `{>&@}result` sont des erreurs de syntaxe.
  `{&}` référence de variable (table du § 1) ne gêne pas : la position est le receveur
  (§ 5 bis) ; sur le premier mot, c'est l'adverbe. `{|&}` garde son seul sens.
* **D'autres adverbes, pour d'autres TIP.** `{&}exec` suffit à montrer qu'un préfixe sur le
  premier mot est possible : la tête appartient à l'appel, la rection la vérifie, la
  commande la lit. Le délai maximal, `{-timeout=2000}exec …` (en ms, comme `vwait
  -timeout` et `after`), relève d'une TIP à part entière. Questions déjà relevées :
  une règle `-nom=valeur` dans une tête en tiret (noyau `-nom`, la valeur lue par la
  commande ; ou la forme famille `{-timeout(2000)}`, § 3.9) ; à l'expiration,
  tuer les processus du tube et lever `CHILDTIMEOUT` avec la sortie déjà reçue ; tuer
  aussi les petits-enfants (groupe de processus sous Unix, « job object » sous Windows)
  ou seulement les processus lancés par `exec` ; attendre sans boucle d'événements ;
  `{&}` et `-timeout` s'excluent. Le cœur n'a pas de primitive pour tuer un processus.
* **Petits défauts d'`exec` relevés en chemin** (hors TIP, idées possibles, vérifiés sous
  Linux en lecture classique) : un caractère NUL tronque un argument sans rien dire
  (`exec printf %s a\0b` reçoit `a`) ; `|x` en dernier mot donne « illegal use of | »
  alors qu'au milieu il passe comme argument ; la sortie est décodée avec le profil
  `replace` (un octet invalide devient un caractère, sans erreur), même avec un
  encodage nommé `{>@(enc=X)}result` ; `open |` n'a pas de lecture stricte (un `>` de la
  liste reste une redirection ; rejoint la forme chaîne d'une liste de mots, A2).
* Plus tard : `{|}` en tête du premier mot à la place d'`exec` (registre du premier mot,
  § 5 bis). L'arrière-plan s'y écrit `{|(&)}prog` : un second adverbe sur un mot qui a
  déjà une tête devient un paramètre de cette tête (§ 3.9), sans vocabulaire de têtes
  combinées ni question d'ordre. `{&|}` est écarté : il ne différerait de `{|&}` (l'erreur
  de l'étape précédente entre dans le tube) que par l'ordre des caractères. La forme se
  compose (`{|(&,timeout=2000)}prog`, `{|(&,quote=cmd)}cmd.exe /c …`, § 4.3 bis) et
  rejoint `{&}exec` : même sens, la tête libre d'un nom prend `{&}`, celle de `{|}` prend
  le paramètre. L'arrière-plan porte sur tout le tube : `&` n'est admis que sur le premier
  `{|}`, une erreur sur une étape du milieu ; `quote=` porte sur l'étape et va sur
  n'importe laquelle. Le parseur lit déjà la forme (aujourd'hui : « unknown parameter "&"
  on {|}: it accepts none ») ; non fait.
* (Attention : `-d" "` coupe en `-d"` et `"` en Tcl ; écrire `"-d "`.)

### 4.3 Les redirections et les destinations nommées

La tête porte toute la syntaxe ; la valeur n'est qu'une donnée : un nom de fichier
(toujours, même `@x`), un texte, ou un nom de canal.

| Écriture | Destination | Aujourd'hui |
|---|---|---|
| `{<}$f`, `{<<}$texte`, `{<@}$canal` | l'entrée de la première étape | `<`, `<<`, `<@` |
| `{>}$f`, `{>>}$f`, `{>@}$canal` | la sortie de la dernière (écraser, ajouter, canal) | `>`, `>>`, `>@` |
| `{2>}$f`, `{2>>}$f`, `{2>@}$canal` | la sortie d'erreur de toutes | `2>`, `2>>`, `2>@` |
| `{>&}$f`, `{>>&}$f`, `{>&@}$canal` | sortie et erreur ensemble | `>&`, `>>&`, `>&@` |
| <code>{&#124;&amp;}prog</code> | l'erreur de l'étape précédente entre dans le tube | <code>&#124;&amp;</code> |
| `{>@}result` | le résultat (le défaut de stdout) | — |
| `{2>@}result` | l'erreur jointe au résultat | `2>@1` |
| `{>@}null`, `{2>@}null`, `{<@}null` | le périphérique nul | — |
| (défaut de stderr) | une erreur Tcl de ce texte | idem |

`result` et `null` sont réservés comme noms de canal : Tcl ne nomme jamais un canal ainsi
(`file3`, `sock5`, `stdout`…), et la place réservée est celle d'un nom de canal, jamais
celle d'un chemin. `{2>@}stderr` est le `2>@stderr` actuel. En réserve : `{2>@}error`
explicite, `{2>$}var` (un flux dans une variable).

**L'encodage** (têtes qualifiées, § 3.9). `<<` et le résultat sont les deux seuls endroits
où Tcl convertit entre texte et octets ; leur tête prend un paramètre :

| Écriture | Sens |
|---|---|
| `{<<(enc=X)}$texte` | le texte, encodé en X (strict : un caractère inencodable est une erreur) |
| `{<<(binary)}$octets` | les octets tels quels (un caractère au-delà de 0xFF est une erreur) |
| `{>@(enc=X)}result` | le résultat, décodé depuis X |
| `{>@(binary)}result` | le résultat en octets : ni traduction de fin de ligne, ni saut de ligne final retiré |

Sans paramètre, rien ne change : l'encodage système pour `<<`, `-encoding` (TIP 716) pour
le résultat. `-encoding` et les paramètres de `{>@}result` s'excluent ; `binary` et `enc`
aussi. Les autres têtes n'en prennent pas (un fichier, un canal passent des octets).
La TIP 716 avait exclu `<<` de `-encoding` à dessein : c'est le mot qui porte son encodage.

Comme aujourd'hui, une entrée, une sortie et une erreur pour tout le tube. Un flux se
redirige **une fois** : une seconde redirection est une erreur, la place est gardée au tee.

**Le `tee`** (à venir, avec `{|#!tcl}`, qui demande la même mécanique). Une redirection
placée dans une étape s'appliquera à cette étape ; si l'étape est aussi suivie d'un `{|}`,
sa sortie ira aux deux. Plusieurs redirections d'un même flux le dupliqueront. Coût : Tcl
s'interpose (`chan pipe`, copies `fcopy`) au lieu de relier les descripteurs ; portable,
Windows compris ; seules les étapes qui dupliquent paient.

*Réalisation* (patch `exec-strict`) : `TclCreatePipeline` est découpée en une lecture et un
lancement. La lecture classique (`ClassicRedirections`, le code d'origine déplacé tel quel,
puis `ClassicStages`, la coupe sur `|`) ou stricte (`StrictRedirections` : la syntaxe
d'abord, sans rien ouvrir, puis la plomberie) remplit une description (`PipeIO` : entrée,
sortie, erreur ; `PipeStage` : les étapes en indices, non plus en chaînes `|`) ; `PipeRun`
complète les défauts et crée un processus par étape. `exec` passe en lecture stricte dès
qu'un mot porte une tête (`TclOpenCommandChannelObjv`) ; sa rection admet les têtes de
`TclPipeHeads` et l'adverbe `&` (patch `exec-fond` : lu sur `objv[0]` comme celui de
`puts` ; sans `TCL_STDOUT`, la lecture stricte refuse `result`). Tests : `exec.test`
(exec-23.1 à 23.24), t177.

### 4.3 bis La ligne de commande Windows

Sous Unix, un programme reçoit un tableau d'arguments : rien n'est reconstruit. Sous
Windows, il reçoit **une seule ligne**, que chaque programme redécoupe à sa façon ; un
`.bat` ou un `.cmd` passe par `cmd.exe`, qui développe `%NOM%` (même entre guillemets) et
`!NOM!`, et lit `& | < > ^` comme des opérateurs. Le manuel d'`exec` l'assume pour `%`
(retiré en 8.6.14, « une solution par paramètres de commande est envisagée ») ; c'est la
famille « BatBadBut » (2024 : Rust, Node, PHP…).

**La règle : une liste d'arguments Tcl reste une liste.** En lecture stricte, `exec`
reconstruit la ligne pour que le programme reçoive exactement cette liste :

* un `.exe` : la règle inverse de la bibliothèque C de Microsoft (guillemets si blanc ou
  guillemet, antislashs doublés devant un guillemet) ;
* un `.bat`, un `.cmd` : `cmd.exe /d /e:ON /v:OFF /c "…"`, lancé par son chemin complet ;
  chaque argument entre guillemets, `%` → `%%cd:~,%` (une sous-chaîne vide : pas de
  développement), `"` → `""`, antislashs doublés devant un guillemet ou la fin ; un saut
  de ligne est refusé (`cmd` termine la ligne). `/d` coupe l'`AutoRun` du registre,
  `/v:OFF` l'expansion retardée (`!`) quel que soit le registre. Un batch qui active
  lui-même l'expansion retardée puis lit `%1` réinterprète ses arguments : c'est son
  affaire, comme un script shell qui ferait `eval "$1"`.

Trois têtes, pour dire ce que Tcl ne peut pas deviner :

| Tête | Sens | Sous Unix |
|---|---|---|
| `{%%}NOM` | `"%NOM%"`, développé par `cmd` : un batch seulement ; pour une variable ordinaire `$::env(NOM)` suffit, `{%%}` sert aux variables de `cmd` (`%CD%`, `%DATE%`, `%RANDOM%`, `%PATH:~0,10%`) | erreur |
| `{"}mot` | `"mot"` tel quel, sans échappement : les programmes dont les guillemets sont de la syntaxe (`find /c {"}Test f`) ; un `"` dedans ou un `\` final est une erreur | sans effet (le mot est une donnée) |
| `{-raw}texte` | inséré tel quel dans la ligne : l'auteur écrit la syntaxe de la cible (`explorer {-raw}/select,"$chemin"`, `msiexec {-raw}PROP="a b"`) | erreur |

La lecture classique (sans tête) ne change pas : `BuildCommandLine` et ses heuristiques.

**Le motif de fichiers : `{%}motif`.** `%` est la signification « motif glob » (§ 2 bis) ;
dans `exec`, le motif est remplacé par les noms des fichiers qu'il désigne, avant toute
lecture du pipeline : `exec wc -l {%}*.c`, sans `{*}[glob *.c]`. Aucun fichier est une erreur
(« no files matched glob pattern "*.zz" »), comme `glob` : jamais un mot de moins, ce qui
changerait la commande (`rm {%}*.tmp`). La commande reste en lecture stricte (§ 4.3 bis) : un
nom de fichier est un argument, jamais une redirection, même s'il commence par `>`. Le motif
est lu par Tcl, pas par un shell : mêmes règles sous Unix et Windows. `{%%}` (la variable de
`cmd`, ci-dessus) porte le signe doublé, comme `%%` dans un batch. Hors d'`exec`, un `{%}`
qui atteindrait la lecture du pipeline (`open "|…"` ne voit que des chaînes) est refusé.
Réalisation : patch `motif-glob` (`tclIOCmd.c` : `Tcl_ExecObjCmd` développe, puis
`ExecObjCmdInner` ; `tclPipe.c` : `{%%}` pour `PH_ENV`, `PH_GLOB` ; `tclCmdIL.c` : `lsearch
{%}`) ; tests exec-23.46, 23.47, t192.

**Extension possible : la règle de l'étape.** Le choix par l'extension ne voit pas un
`.exe` qui passe sa ligne à `cmd` : `exec {|}cmd.exe /c commande $arg` cite selon la
bibliothèque C, mais c'est `cmd` qui lit la ligne, et BatBadBut revient ; de même pour
les lanceurs qui relaient vers `cmd`. Une tête qualifiée (§ 3.9) dirait la règle de
l'étape :

```tcl
exec {|(quote=cmd)}cmd.exe /c commande $arg
```

Consigné, non fait : aujourd'hui `{|}` ne prend pas de paramètre, et cette forme est une
erreur (règle stricte).

*Limite constatée sous Windows* : un guillemet dans un argument de `.bat` est transmis
sans danger (`""`, rien n'est exécuté), mais sa valeur n'est pas définie : `cmd.exe` n'a
pas de règle pour le décoder, et un programme relayé par le batch le lit selon sa
bibliothèque C (`msvcrt.dll` referme les guillemets après `""`, UCRT non). L'aller-retour
exact vaut pour tout le reste (`%`, `&`, `!`, `^`, `|`, `<`, `>`, l'antislash final).

*Réalisation* (patch `exec-windows`) : `tclPipe.c` lit les trois têtes (vérifiées avant
toute ouverture ; `{%%}` et `{-raw}` refusés hors Windows) et donne à chaque argument sa
nature (`TCL_ARG_DATA`, `QUOTE`, `ENV`, `RAW`) ; `TclpCreateProcessEx` la transmet ;
`win/tclWinPipe.c` reconstruit la ligne (`StrictCommandLine`, `ArgvQuote`, `BatQuote`).
Tests : `exec.test` (exec-23.37 à 23.45, dont 4 sous Windows), t179 (qui se vérifie
lui-même : « ok » partout, la même sortie sous Unix et sous Windows).

### 4.4 Comparaison avec aujourd'hui (vérifiée)

```tcl
# Unix, avec le programme tee
set top [exec cut "-d " -f1 access.log | sort | tee trie.txt \
         | uniq -c | sort -rn | tee top.txt]

# portable, Tcl 9 : le tube est coupé en deux
set trie [exec -keepnewline cut "-d " -f1 access.log | sort]
writeFile trie.txt $trie
set top [exec uniq -c << $trie | sort -rn]
writeFile top.txt $top\n
```

| Version | Caractères | Sans blancs | Lignes |
|---|---|---|---|
| proposée | 136 | 91 | 4 |
| `tee` (Unix) | 108 | 76 | 2 |
| Tcl seul (portable) | 154 | 127 | 4 |

Le gain n'est pas la longueur (la version shell est plus courte). Il est ailleurs : portable
(pas de `tee` du système), un vrai flux (la version portable met l'intermédiaire en mémoire),
sûr (seuls les mots marqués sont des redirections), maîtrise des flux (stdout et stderr
nommés, copie dans le résultat et un fichier à la fois).

### 4.5 Une étape Tcl dans le flux : `{|#!tcl}`

```tcl
proc marquer {entree sortie} {
    global suspects                     ;# l'état du programme, en mémoire
    while {[gets $entree ligne] >= 0} {
        set ip [lindex [split $ligne] 0]
        if {[dict exists $suspects $ip]} {
            puts $sortie "[dict get $suspects $ip] $ligne"
        }
    }
}
set suspects [dict create 203.0.113.7 robot 198.51.100.4 scanner]
set bilan [{|}zcat access.log.gz \
           {|#!tcl}marquer \
           {|}cut "-d " -f1 \
           {|}sort {|}uniq -c \
           {|}sort -rn {>}bilan.txt {>}@result]
```

* L'étape est un préfixe de commande ; `exec` ajoute deux canaux. Elle tourne en coroutine,
  reliée par `chan pipe` ; `gets` sans donnée rend la main à la boucle d'événements (comme
  `coroutine::util gets` de tcllib) : tout le tube avance en flux.
* Ce qu'aucun shell ne fait : l'étape partage l'état du programme (variables, base,
  procédures, `clock` et ses fuseaux) et voit ses changements en cours de route.
* Aujourd'hui : `open "|zcat …"`, puis un second `open "|…" r+` piloté par `chan event`,
  fermeture d'un côté (`chan close $c write`) — une trentaine de lignes, et le piège du
  blocage mutuel.
* À prévoir : `exec` fait tourner la boucle d'événements jusqu'à la fin des étapes ; `gets`,
  `puts` non bloquants dans la coroutine ; ses erreurs remontent comme celles d'une étape ;
  sa fin ferme son canal de sortie.

### 4.6 Les exécuteurs : langages, machines

| Étape | Exécuteur |
|---|---|
| <code>{&#124;}prog args</code> | programme externe (le défaut) |
| <code>{&#124;#!tcl}cmd args</code> | coroutine Tcl à deux canaux |
| <code>{&#124;#!ksh}…</code>, <code>{&#124;#!powershell}…</code> | un shell, sa grammaire jusqu'au <code>{&#124;</code> suivant (talon, § 5 bis) |
| <code>{&#124;#!sql}…</code> | une base : en source, les lignes du résultat ; en puits, chaque ligne liée |
| <code>{&#124;(host=srv1)}prog args</code> | n'importe quelle étape, sur une autre machine |

```tcl
set bilan [{|#!sql}select ip from journaux where jour = {#!tcl}$jour \
           {|#!tcl}marquer \
           {|(host=srv1,user=ana)}geoip --pays \
           {|}sort {|}uniq -c \
           {|}sort -rn {>}bilan.txt {>}@result]
```

* Registre d'exécuteurs par interpréteur : nom, analyse éventuelle (talon), démarrage avec
  trois canaux, paramètres acceptés (forme famille, § 3.9 ; forme substituée
  `"|(host=$machine)"prog`). Les programmes externes en sont le premier membre ; l'exécution
  distante enveloppe un autre exécuteur (`ssh`, ou un interpréteur Tcl distant, `comm`).
* Une valeur Tcl n'entre dans `{|#!sql}` ou `{|#!ksh}` que par `{#!tcl}`, citée ou liée.
* Interpréteurs sûrs : refuser les exécuteurs externes, distants, de langage.

### 4.7 Vérifier le type en cours de flux

**D'abord sans nouvelle syntaxe : une étape de contrôle.**

```tcl
{|}zcat mesures.gz {|#!tcl}type check list(3).double {|}…
```

* `type check T` (préfixe fourni) : lit une ligne, la valide contre T, la transmet ou
  échoue. Paramètres : `{|#!tcl(rejets=rejets.txt)}type check T` (détourner les lignes
  invalides au lieu d'échouer), `cast` (convertir par `type cast` au lieu de valider).
* **Entre deux mondes typés** (deux étapes Tcl, une machine distante), une ligne porte le
  texte canonique (`type canonic -list`, `type parse`) : le type traverse le tube, et
  l'étape suivante reçoit des valeurs typées, pas des chaînes.
* Sucre éventuel, plus tard : un tube typé (un type sur le signe `{|…}` lui-même), qui
  insérerait cette étape tout seul.

## 4 bis. Cas 4 — `puts` : lever une ambiguïté d'arité

`puts ?-nonewline? ?canal? texte` : avec deux mots, le premier est le canal ; impossible
d'ajouter des textes. Le canal marqué lève l'ambiguïté :

```tcl
puts {>@}stderr "x = " $x ", y = " $y    ;# un canal ; les données, bout à bout
puts {>}journal.txt "x = " $x           ;# un fichier (comme pour exec)
```

* `{>@}`, `{>}`, `{>>}` : la famille « destination » du registre (§ 2 bis), le vocabulaire
  d'`exec` : `{>@}` un canal, `{>}` un fichier écrasé, `{>>}` un fichier complété.
  `{>}stdout` écrit donc dans un fichier nommé `stdout`.
* `puts a b c` sans tête est aujourd'hui `wrong # args`, et le reste : plusieurs données
  seulement si une tête le dit. `puts a b` garde son sens (canal `a`) ; écrire
  `puts {>@}stdout a b`.
* Règle générale possible : l'étiquette `{/chan}stderr` (arguments nommés pour les
  commandes C).
* `"x = "$x` ne concatène pas : la zone des guillemets est l'annotation substituée (§ 3.7).

**`{--}mot` : « ce mot n'est pas une option ».** Sens générique, lu par le receveur. Règle
l'erreur classique `regexp $re $s` quand `$re` commence par `-`, et `puts {--}-nonewline`.
Exception à la règle stricte : toute commande accepte `{--}` (un mot sans options n'en est
trivialement pas une) ; les commandes à options le lisent par un point commun
(`TclIsOptionWord`). Remplace le mot séparé `--`, que peu de commandes connaissent.

## 5. Cas 3 — `set` et les types : le receveur interprète

(Fait, 6 décembre ; détails dans l'inventaire § 7.) Le sens de `{X}` dépend du contrat :
nominal converti ou vérifié sous un scalaire, élément typé sous `any`, confirmation sous une
liste de produits. Sans contrat : note si X n'est pas un type ; refus si X est un type
connu (« ambiguous: write {{X}()} for the type, {(X)} for a note »). `{list}` vaut
`list<any>`. Convertir reste `type cast T $v`. Piste : le genre `to`,
`{fahrenheit{to}celsius}$T`.

## 5 bis. Cas 5 — le premier mot

Le premier mot choisit la routine : son annotation agit sur l'appel lui-même.

**Registre de préfixes.** `{X}cmd a b` équivaut à `X cmd a b`, où `X` est un préfixe de
commande enregistré pour ce signe (idée « interp prefix » du wiki). Les mots sont déjà
substitués au point d'appel : plus de `[list …]` à **écrire**.

Le gain est d'écriture, pas de vitesse : `TclEvalObjEx` a déjà un raccourci pour une liste
canonique (`TclListObjIsCanonical`) — elle est évaluée par `Tcl_EvalObjv` sur ses éléments,
sans chaîne ni nouvelle analyse, donc `uplevel 1 [list set x 1]` ne coûte pas de citation à
l'exécution. C'est aussi le chemin d'implantation : le préfixe construit la liste
`{X cmd a b}` et passe par ce raccourci. Les éléments gardent leurs objets ; la liste est
une citation, elle livre les prépositions à la commande appelée (§ 3.8).

| Écriture | Équivalent |
|---|---|
| `{^}set x 1` | `uplevel 1 [list set x 1]` |
| `{::geo}aire $c` | `namespace inscope ::geo aire $c` |
| `{->}cmd a b` | `tailcall cmd a b` |
| `{!}cmd a` | appel sans `unknown` |
| `{int}calcul a b` | `type cast int [calcul a b]` (contrat du résultat) |

À fixer : `info level 0` (le préfixe compris, comme un alias) ; les signes déjà pris ailleurs
(`{?}`, voir les conjonctions ci-dessous) — la position est le receveur. Un préfixe du premier
mot qui n'est pas dans ce registre est un adverbe, lu par le verbe (§ 3.8).

**Les conjonctions : `{?}`, `{&&}`, `{||}`.** Entre propositions entières, à la manière
du shell :

```tcl
set mode [{?}[file exists $f] {&&}[lire $f] {||}[défaut]]
set mode [if {[file exists $f]} {lire $f} else {défaut}]          ;# aujourd'hui
set mode [expr {[file exists $f] ? [lire $f] : [défaut]}]         ;# ou
```

* **Le parseur seul.** Tous les mots d'une commande sont substitués avant l'appel ; lue
  normalement, la ligne exécuterait les trois commandes. Les conjonctions (ponctuation :
  génériques) font de la ligne des sauts conditionnels à la compilation, comme `&&` dans
  `expr`. Premier préfixe qui **retarde** une substitution (`{*}` et `{#}` transforment des
  mots déjà substitués) : à dire dans la TIP.
* **Si/sinon, plutôt que le shell.** Le shell fait `(a && b) || c` : si `b` échoue, `c`
  s'exécute aussi. Proposé : `{?}` « si », `{&&}` « alors », `{||}` « sinon » ; plusieurs
  `{&&}` s'enchaînent.
* **« Oui »** : la valeur booléenne du résultat (comme `if`) ; les erreurs se propagent. La
  version « statut » (`TCL_OK` vaut oui, comme `catch` et le shell) : un autre préfixe, si
  on la veut.
* **Valeur** : celle de la dernière proposition évaluée.
* Famille de `{|}` : le tube d'`exec` pourrait devenir une conjonction entre commandes Tcl,
  ce qui rejoint l'étape coroutine `{|#!tcl}` (§ 4.5).

**Régler la résolution du nom, appel par appel : `{!}`.** Les étapes de la résolution :
espace courant ; `path` (le `namespace path`) ; `global` (`::`) ; `unknown` (le gestionnaire
de l'espace de noms) ; puis, dans le `unknown` par défaut : `load` (chargement automatique),
`exec` (programme externe, interactif), `abbrev` (préfixe unique, interactif).

```tcl
{!}cmd a b                        ;# strict : l'espace courant seulement
{!(path,global)}cmd a b          ;# ce qui est permis, en liste positive
{!(load)}cmd a b                 ;# strict, sauf le chargement automatique
{!(path=::test)}cmd a b          ;# chercher dans ::test au lieu de l'espace courant
"!(path=$espaceDeTest,global)"cmd a b   ;# la même, substituée (§ 3.7)
```

* Les paramètres (forme famille, § 3.9) sont lus par le répartiteur : des noms d'étapes
  permises, et des valeurs (`path=…` remplace l'espace courant et son
  chemin par la liste donnée ; `global` reste une permission à part).
* Liste positive : une étape ajoutée par une future version reste coupée dans un appel strict.
* Différence avec `{::geo}aire` : `path=` choisit seulement **où trouver** la commande ;
  `{::geo}` l'**exécute** dans l'espace `::geo`.
* Usage : les tests (forcer une version de test d'une commande), le code qui veut un appel
  déterministe. Limite : l'annotation ne règle que l'appel annoté ; pour les appels internes
  au code testé, le réglage par portée reste `namespace path`.
* **Réordonner** : `path=` est une liste ordonnée, et `global` peut y prendre n'importe quelle
  place ; `path=::test,global` place un espace de test avant `::` et sans l'espace courant.
* Exemple (comparer des versions, avec repli sur `::` pour ce qu'une version ne redéfinit
  pas — un nom qualifié `${try}::cmd` échouerait) :

      foreach try {::test1 ::test2 ::test3} {
          timerate {
              "!{}path=$try,global"cmd a b
          }
      }

* Le cache de résolution (type interne `cmdName`) doit tenir compte du chemin, ou être
  contourné, quand `path=` varie. Le texte de l'annotation garde sa forme analysée dans son
  objet : seul le premier tour paie, la mesure reste juste.
* **Historique.** Changer l'ordre pour tout un espace de noms a été tenté et retiré :
  TIP 52 (hiérarchie complète), TIP 142 (une variable donnant l'ordre en liste). Adoptés :
  TIP 229 (`namespace path` : l'espace courant toujours en tête, `::` toujours en queue,
  le milieu réglable) et TIP 181 (`namespace unknown`). Récents : TIP 283 (ensembles),
  TIP 278 (variables, 9.0 : plus de repli global pour les noms relatifs), TIP 689
  (`namespace unknown` indépendant de l'espace appelant). `path=` reprend l'ordre explicite
  de la 142, mais **local à un appel écrit à cet endroit** : pas le risque qui a fait
  retirer les tentatives globales.
* Implantation : `path`, `global` dans la recherche en C (`TclLookupCommand`) ; `load`,
  `exec`, `abbrev` vivent dans le `unknown` par défaut (init.tcl) : il faut lui transmettre
  les étapes permises, ou les porter en C. Un `unknown` personnalisé ne se règle qu'en tout
  ou rien.

**Langages invités.** `{#!lang}` entre dans un langage, `{#!tcl}` en ressort :

```tcl
{#!bash}ls -l "$HOME" | grep {#!tcl}$motif > /tmp/sortie; echo fini
{#!sql}select * from clients where nom = {#!tcl}$nom and age > 30
```

Le shebang délègue **l'analyse** : un talon C, enregistré par langage, lit la suite du
source avec sa grammaire, rend des jetons et le nombre de caractères consommés.

```tcl
typedef int (Tcl_LangParseProc)(Tcl_Interp *interp, const char *start,
        Tcl_Size numBytes, Tcl_Parse *parsePtr, Tcl_Size *consumedPtr);
typedef int (Tcl_LangEvalProc)(Tcl_Interp *interp, Tcl_Size objc,
        Tcl_Obj *const objv[], const unsigned char *kinds);
int Tcl_RegisterLanguage(Tcl_Interp *interp, const char *name,
        Tcl_LangParseProc *parseProc, Tcl_LangEvalProc *evalProc);
```

* Jetons : `TCL_TOKEN_FOREIGN` (nom du langage), sous-jetons `TEXT` (code, jamais substitué)
  ou mot Tcl (donnée : chaque `{#!tcl}mot`, dont la fin est trouvée en rappelant
  l'analyseur de mots de Tcl, à exposer : `Tcl_ParseWord`).
* Compilation ordinaire : littéraux pour le code, substitutions pour les données, puis
  `evalProc` avec le tableau marqué. bash : données citées, `bash -c` ; SQL : requête
  préparée, données liées. **Aucune donnée n'entre comme code** : fin des injections.
* Limites : dans un corps entre accolades, le compteur passe d'abord (accolades du code
  invité équilibrées) ; `info complete` doit consulter le talon ; langage inconnu : erreur
  à l'analyse ; désactivé dans un interpréteur sûr.
* Mécanisme de cœur (API publique, nouveau jeton) : sa propre TIP, citée par la TIP 1.

## 6. Pistes : `switch` à domaines, étiquettes `{:}`

```tcl
switch $val {
    {<}0  {…}
    {==}0 {…}
    {>}0  {…}
}
```

Compilé en suite de comparaisons ; la table de sauts reste pour les suites de motifs exacts
littéraux.

`{:}` n'est pas un `goto` libre : c'est une **étiquette de structure**, résolue à la
compilation quand la structure est compilée en une seule unité de bytecode (boucles mises en
ligne, branches d'un `switch`), par un code de retour qui porte l'étiquette sinon.

* Boucles nommées : `{:}lignes foreach … { … continue {:}lignes }`.
* `goto case` : aller à une autre branche d'un `switch` (automates, analyseurs lexicaux) ;
  un saut dans une table de sauts coûte une instruction. La pose de l'étiquette sur une
  branche (mot du motif, corps, mot à part lu par `switch`) reste à choisir.

Chantier du compilateur des structures de contrôle : réservé, pas construit maintenant.

## 6 ter. La persistance des objets : la TIP 126 et la structure

**V3 : la perte par conversion est réglée.** La discussion « Object Type Control » (2003)
distinguait deux pertes de la représentation interne : par conversion (`llength
[makemagicobj]` écrase la représentation) et par passage dans une chaîne. Pour la première,
ses deux idées sont celles de la V3 : la conversion « pilotée par la source » (jyl) est le
`contentProc(want)` — le type fournit un contenu de la sorte voulue, refuse, ou rend son
contenu ; le drapeau « ne me convertis pas » (dkf) est l'enveloppe transparente — le cœur
travaille sur le contenu, l'enveloppe reste. Une extension dont le type adopte la V3 est
protégée.

**La structure plutôt que la chaîne riche.** La TIP 126 (DKF, « Rich Strings ») fait survivre
les objets dans une chaîne, par des tranches. Avec les types, on garde la structure :

```tcl
# set var x${a}y${b}z        ;# TIP 126 : caractères 1-3 → Ob1, 5-7 → Ob2
set {list}var x $a y $b z     ;# indice 1 → Ob1, indice 3 → Ob2
# set c [string range $var 1 3]
set c $var(1)                 ;# précisément [set c $a]
# set d [string range $var 5 7]
set d $var(3)                 ;# précisément [set d $b]
```

Vérifié : `$var(1)` contient l'objet même de `$a` (même pointeur, représentation interne
intacte) ; la chaîne reste `x {k 1} y {p q r} z` (EIAS) ; les objets vivent aussi longtemps
que la liste. Ni tranches, ni nouveau champ dans `Tcl_Obj`, ni version majeure. Les
métadonnées disent ce qu'est la valeur au lieu de l'encoder dedans.

Reste le code qui **fabrique** des chaînes puis les fait relire (un rappel construit par
`"…$obj…"`, les `%W` de Tk) : la pratique `[list cmd $obj]` y répond, `TclEvalObjEx`
évaluant une liste canonique sans la relire. Argument pour la discussion : les besoins de la
TIP 126 sont couverts dès qu'on garde la structure ; les types la rendent facile à écrire et
à transporter.

À faire : un élément `any` sort aujourd'hui enveloppé (« typé `any` », le type d'élément
posé à la sortie) ; pour `any`, rendre l'élément lui-même (même pointeur que `$a`).

## 6 quater. Le script structuré

`[list cmd arg arg]` ne fait qu'une commande ; dès qu'il en faut plusieurs, on repasse par la
chaîne et l'on perd les objets. Un **script** typé est une liste de commandes :

```tcl
type def command {{list}l, {string}s, {expr}e, {words}words}   ;# une somme étiquetée
type def script  {list.command}                     ;# + chaîne par jointure (ci-dessous)
```

Les deux types sont intégrés (réservés : ni masqués ni redéfinis).

```tcl
after 100 [script {/l}[list set a 1] \
                  {/e}{b = $a * 10} \
                  {/s}{puts $a} \
                  {/l}[list incr compte]]
```

| Variante | Contenu | Exécution | Substitution |
|---|---|---|---|
| `/l` | une commande déjà construite | `Tcl_EvalObjv` sur ses mots | aucune : objets intacts, pas d'injection |
| `/s` | un morceau de script ordinaire | analysé puis évalué | à l'exécution |
| `/e` | une expression (affectation comprise), rangée en arbre (type `expr`) | `Tcl_ExprObj` sur son texte source, bytecode gardé | à l'exécution |
| `/words` | des mots source, une liste (type `words`) | les mots joints, évalués comme un script | à l'évaluation |

* **L'ambiguïté levée par le type** : une liste de listes est aussi une commande valide
  (`eval {{puts a} {puts b}}` appelle une commande `puts a`) ; seule la métadonnée dit
  « suite de commandes ». `TclEvalObjEx` évalue une valeur `script` commande par commande,
  sans passer par sa chaîne, avec la sémantique d'un script : le premier code autre que
  `TCL_OK` arrête (`break`, `continue`, `return` et les erreurs traversent), le résultat
  est celui de la dernière commande, `TCL_EVAL_GLOBAL` (`uplevel #0`, `after`) évalue au
  niveau global. `errorInfo` dit où : `(structured script, command 2, /s)`. Partout où
  le cœur évalue un objet (`eval`, `uplevel`, `after`, `catch`, `if`…) le script marche
  donc tel quel.
* **Un texte devient un script.** `set {script}s {set a 1; puts $a}` ou un paramètre
  `{script}corps` lit le texte commande par commande (`Tcl_ParseCommand`) : chaque commande
  est un `command/words`, les commentaires disparaissent. Une liste bâtie sans texte reste
  une liste de commandes. Un script dont aucune commande n'est `/l` s'évalue par sa source
  gardée (le texte d'origine, ou un texte recomposé une fois ; § 0 ter), compilée une fois ;
  un `/l` impose l'évaluation commande par commande (ses mots gardent leurs têtes).
* **Les déclarations** : `[call set {int}b 0]` — `call` construit une commande `/l` qui
  garde les têtes de ses mots ; l'évaluation de `/l` est une citation et les livre au verbe
  (§ 3.8). Une valeur `command` seule s'évalue aussi sans passer par sa chaîne (`eval`,
  `uplevel`, `after`), et sa chaîne garde les têtes.
* **Une donnée ou un appel** (13 décembre). Une liste sert à deux choses : une donnée, et un
  appel. `list` et `lappend` sans type restent ambivalents (ils gardent les têtes ; la
  commande construite les vérifie à l'évaluation). Une valeur rangée (`set`, une liste typée
  et `lappend`, `lset`, `linsert`, `lreplace` sur elle) est une donnée : une préposition y
  est refusée. `call VERBE ?ARG …?` est la construction d'un appel : une valeur `command/l`,
  dont la rection est vérifiée **dès la construction** quand le verbe existe
  (`call concat {zz}5` échoue là où on l'écrit), à l'évaluation sinon. Compléter un appel
  (`linsert`, `lappend`, `lreplace`, `lset` sur une valeur `command/l`) garde les têtes des
  mots ajoutés et vérifie la rection du verbe : l'usage courant des préfixes de commande
  (`{*}[linsert $rappel end $arg]`) ne change pas ; le résultat reste `command/l`.
  Une commande de liste lit une tête de type sur son argument liste (`linsert {command}$L 0
  $p`, `lreplace {command}$L 0 1 …`) ou sur son nom de variable (`lappend {command}cmd
  $arg`, `lset {list.int}v 0 7`) : elle travaille dans ce type, le résultat le garde, et sur
  un nom la tête déclare le contrat comme `set {T}nom`. Pour `command`, seule la forme liste
  a un sens : une liste ordinaire devient `/l`, un appel garde sa variante si son contenu
  est une liste (décidé par le type du contenu, non par le nom de la variante, pour qu'une
  variante ajoutée plus tard en liste en profite), `/s` et `/e` sont refusés ; `{command/l}`
  s'écrit aussi. Réalisation :
  `CallObjCmd`, `TclAnnotCheckDataWord` (`tclAnnotObj.c`), `TclTypedIsCommand`,
  `TclTypedCommandText` (`tclTypeProc.c`) ; patch `donnee-appel` (`tclVar.c` : `set` d'une
  préposition ; `tclBasic.c` : une valeur `command` s'évalue comme un script d'une
  commande) ; `TclListCmdTyped`, `TclCommandListForm` (`tclAnnotObj.c`) et patch
  `tete-liste` (`tclCmdIL.c`, `tclVar.c` : le relais des quatre commandes) ; t182.
* **La chaîne par jointure** : les textes source des commandes, un par ligne — `/l` en
  liste canonique, `/s` tel quel, `/e` en `expr {…}`, et un mot annoté **avec son
  annotation** (texte canonique : l'annotation fait partie de la syntaxe du langage).
  Relu, le script redonne les mêmes commandes et les mêmes annotations ; seule l'identité
  des objets se perd. Le même mécanisme, avec `""`, donne la chaîne riche. À fixer :
  comment un type déclare sa forme chaîne (`-join` à `type def`, et un texte source par
  variante).
* **Le constructeur** est une procédure typée :

      proc {script}script {{script}args} { set args }

  Les mots de `args` variadique sont des arguments de constructeur : chacun lit son
  étiquette dans le contexte de l'élément, comme dans `set {list.T}x a b c`
  (`TclTypedBuildArgs`). Déclarer `{script}args` (le type nominal) ; avec
  `{list.command}args`, rendre un `script` demande `type cast script`, comme tout passage
  vers un type nominal. Un mot sans étiquette est refusé (il irait dans les trois
  variantes). Test t172.
* **Réalisation** : `TclTypedEvalScript` et `TclTypedScriptText` (`tclTypeProc.c`), la
  forme chaîne dans `UpdateStringOfAnnotated` ; dans le cœur, quatre lignes en tête de
  `TclNREvalObjEx` (`noyau/script-structure.patch`).
* **L'expression en arbre : le type réservé `expr`** (13 décembre). L'analogue, pour les
  expressions, des commandes de liste sur un appel : l'arbre canonique (binaire) est modélisé
  par un type récursif, et les chemins existants le parcourent (`$E(<left><right>)`, `<**>`).
  Chaque nœud est une liste dont le premier élément, `kind`, dit la variante (`n`, `pre`,
  `call`, `tuple`, `seq`, `var`, `word`, `lit`, `str`, `cmd`, `sub`) : la somme est disjointe
  par ce littéral (une chaîne seule ne dirait pas une feuille d'un nœud de trois éléments,
  EIAS). Le littéral s'écrit en type constant, `{"n"}kind` (décidé avec l'utilisateur : le
  sens de `"n"` dans une somme, sans types auxiliaires) ; un champ constant omis prend sa
  seule valeur. Écarté : un défaut `{string}kind ?= n`, qui ne restreint pas la valeur (la
  somme ne serait plus disjointe). Chaque variante expose son contenu dans le type qui a déjà les opérations : les
  arguments d'une fonction, les éléments d'un tuple, les instructions d'une suite sont des
  listes d'expressions (les chaînes de `,` et de `;`, binaires dans l'arbre canonique, y sont
  à plat ; l'écriture les reconstruit) ; une chaîne se complète par `append` ; une expression
  imbriquée `[( … )]` est une arête. La chaîne d'une valeur `expr` est son texte source (avec
  les seules parenthèses nécessaires) ; le cœur la lit en texte (`expr $E`). Écarté :
  numéroter les feuilles (`{leaf}1`), fragile ; un prédicat désigne le nœud par ce qu'il
  est. Une commande `[cmd]` reste un texte (`.script`) : ses mots portent des substitutions,
  qu'une forme `/l` ne garderait pas ; une variante de mots source serait la piste.
* **Les prédicats de chemin** `((…))` après `<**>` ou `<*>` : `.membre` (choisi plutôt que
  `/membre`, qui est la division d'`expr` et le signe des variantes) et `$` pour le nœud, un
  membre absent ne retient pas le nœud ; l'écriture passe à **tous** les nœuds retenus
  (`set {E(<**>((.name eq "a")))} {expr}{$q - 1}` substitue une variable). La syntaxe d'un prédicat est vérifiée à la compilation du chemin, une fois. Réalisation :
  `tclTypeExprTree.c` (`TclExprTreeOfText`, `TclExprTreeText`, `TclExprTreeNormalize` : un
  texte devient un arbre à la validation), `tclTypePath.c` (`IS_PRED`, `PredHolds`,
  `PredWrite` ; deux arêtes qui ne diffèrent que par la variante se suivent par un pas
  transparent), `tclAnnotObj.c` (la chaîne et le contenu lu par le cœur) ; pas de patch du
  cœur ; t183. `command/e` est une valeur du type `expr` (13 décembre, après midi) :
  `set {command}c {/e}{$a * 2}` range l'arbre, la chaîne est le source, `eval` évalue le
  source, `$c(e.left.name)` lit l'arbre ; un texte nu ne va plus dans `/e` (il n'est pas un
  arbre : « fits variants l and s »). Le bytecode d'une valeur `expr` est gardé par sa
  source (le nœud Source, § 0 ter).
* **Les mots source : `/words`** (13 décembre, décidé avec l'utilisateur : le nom des règles de
  Tcl ; `/call` aurait doublé la commande `call` et la variante `call` d'`expr`). Une liste
  dont chaque élément est le texte source d'un mot, substitué à l'évaluation : à côté de
  `call` (des valeurs, tout de suite), un appel paresseux mais structuré (un rappel). Sert
  aussi au membre `script` d'un nœud `cmd` d'`expr`, et aux scripts (une commande lue d'un
  texte). Un argument d'une commande de liste donne **un mot** (comme `lappend` partout),
  et ce mot est une **valeur**, protégée ; `{words}X` donne le source `X`. Règle d'EIAS : la
  chaîne d'une valeur `words` est la commande ; un texte se lit en commande
  (`Tcl_ParseCommand`), une liste bâtie sans texte (par les commandes de liste) est déjà des
  mots. La rection d'un `/words` se vérifie à l'évaluation (ses mots sont du source).
  Réalisation : `TclWordsOfText`, `TclWordsText`, `TclWordsSourceOf`, `TclIsWordsValue`
  (`tclTypeExprTree.c`) ; t184.
* **Un `/s` se lit en mots** (13 décembre, avec l'utilisateur) : une commande de liste prend un
  appel `/s` par ses mots source (la vue liste, `TclAnnotWordsView`, gardée avec l'objet), et
  une modification le rend `command/words` (`TclCommandSToWords`) ; avant, il était un seul
  élément, et `lappend` sous contrat échouait par « fits variants ». `/e` reste refusé, un
  `/s` de plusieurs commandes aussi. Une liste de valeurs mise sous `{command/words}` (ou
  `{command/s}`) donne des mots-valeurs.
* Plus tard : le bytecode des `/s` rangé dans l'enveloppe, à côté de la structure. Obstacle d'écosystème :
  les commandes qui stockent un script en `char *` (certains `bind`) perdent la structure.

## 6 bis. Questions de fond (à régler par la TIP 1)

1. **La rection des commandes.** La règle stricte suppose que chaque commande sait ce
   qu'elle admet. Commandes C : `Tcl_SetCommandAnnotations`, au niveau du verbe
   (prépositions, adverbes), le détail par argument restant à la commande, comme ses
   options. Procédures : question ouverte (§ 3.8). Sert au refus avant l'appel, au message
   (« must be ~, eq, == »), à l'introspection, à la complétion.
2. **EIAS.** L'annotation n'est pas dans la chaîne : `set a {int}5; string length $a` vaut 1.
   Ce qui survit au passage par la chaîne : rien (ni type, ni notes, ni option). Ce qui
   transporte entre deux mondes : le texte canonique (`type canonic`, `type parse`). Réponse
   à la question de la persistance du type interne. Première objection attendue du TCT.
3. **Introspection.** Les annotations d'un appel en cours (`info frame`, `info level 0`
   avec l'adverbe) ; la rection d'une commande ; le texte source d'un mot annoté dans
   `info body` et `errorInfo` (montrer `{~}^a`, pas seulement `^a`).
4. **Sous-commandes.** L'adverbe va sur le dernier mot du nom, celui qui nomme le verbe :
   `dict "-default=$v"get $D k0 k1`, `string {-nocase}match …`. Le relais de l'ensemble
   livre adverbes et prépositions à l'implémentation (§ 3.8).
   *Un nom simple et ses noms composés sous le même mot.* Aujourd'hui, une commande ne peut
   pas être à la fois simple (`log $message`) et un ensemble (`log level debug`) : dès que
   `log` est un ensemble, son premier argument est lu comme un nom de sous-commande. C'est
   encore la donnée qui décide (comme les redirections d'`exec`) : `-unknown` permet un
   repli, mais un message qui vaut `level` est pris pour la sous-commande. `after` vit
   déjà avec ce mélange (`after 100`, `after cancel id`), en le tranchant sur la forme de
   la donnée (un entier ou un nom), `oo::define` sur l'arité (`objc == 3` : un script).
   Dans le cœur, `list` n'a jamais pu avoir de sous-commandes, d'où les 17 commandes
   `l…` ; `dict`, ensemble d'emblée, a dû prendre `dict create` pour constructeur ;
   `chan` double `open`, `gets`, `seek`… sans pouvoir les ranger.
   **Deux régimes.** Une commande neuve (ou récente, comme `dict`) marque la donnée :
   `{--}`, qui dit déjà « ce mot n'est pas une option », dit aussi « ni une
   sous-commande ». Une commande ancienne comme `list` marquerait la sous-commande,
   `list {::}index $L` (`{::}` se lit `list::index`), pour que `list a b c` garde son
   sens ; pure illustration, le changement serait trop ancré pour être accepté.
   *Réalisé pour le premier régime* (patch `ensemble-simple`) : une option d'ensemble
   `-simple préfixe`, la commande de la forme simple, appelée sans argument ou quand le
   premier porte `{--}` ; un mot sans marque reste toujours un nom de sous-commande (la
   donnée ne choisit jamais) ; `{--}` sur un ensemble sans forme simple est une erreur.
   `dict` en est la démonstration : `dict {--}a 1 b 2` vaut `dict create a 1 b 2`, `dict`
   seul un dict vide, `dict {--}get 1` une clé nommée `get`. Un `-unknown` qui renvoie
   vers la forme simple n'y suffisait pas : pas d'appel sans argument, et une donnée qui
   vaut un nom de sous-commande était prise pour elle. Tests : `dict.test` (dict-1.1 à
   1.7), `namespace.test` (namespace-58.x, et `-simple` dans la configuration listée :
   45.1, 47.5, 48.1), t180.
   *Écarté* : greffer à l'appel une sous-commande d'un autre espace de noms,
   `string {::textutil}adjust $t`. Possible, sans effet global ni collision (à la
   différence de `-map`, global, où deux paquets qui greffent le même nom s'écrasent
   sans rien dire), mais le gain est de lisibilité seulement : c'est
   `::textutil::adjust $t`.
5. **Interpréteurs sûrs.** `{#!bash}` vaut `exec`, `{^}` vaut `uplevel` : registre de
   préfixes par interpréteur, avec une politique (refuser, filtrer).
6. **Coût nul sans annotation.** Garantie à écrire et à mesurer : fait pour les types
   (moins de 1 %) et pour le test de substitution (+0,2 à 0,6 % d'instructions, § 3.8) ; à
   refaire pour la règle stricte et les préfixes du premier mot.

Les points 1 et 2 d'abord : sans le 1, la règle stricte ne s'applique pas aux commandes du
cœur ; le 2 est la première objection.

## 7. Suite

*Le parseur* : la reconnaissance des préfixes est une fonction, `ParsePrefixKind`
(`tclParse.c`), qui rend une sorte par préfixe (`PREFIX_EXPAND` pour `{*}`, `PREFIX_ANNOT`
pour `{X}`) ; `Tcl_ParseCommand` en traite chacune par un `case`. Le même test (« une valeur
suit », `PrefixFollows`) sert à la tête entre guillemets (`QuotedPrefix`, § 3.7). Les préfixes génériques
de la table (`{#}`, `{|<}`, `{&}`, les conjonctions, le registre du premier mot) s'y
ajoutent un à un, sans toucher la boucle.

1. Relecture de cette note.
2. Prototype du § 3.8 : les deux enveloppes, la livraison (substitution, citation),
   `annot`, la rection (`Tcl_SetCommandAnnotations`, refus avant l'appel) ; puis `{~}`,
   `{eq}`, `{==}` sur `lsearch` et `dict keys`, et l'adverbe sur `puts`. Retrait du registre
   des annotations fraîches et de `MARK`/`EXPIRE`. Tests. Patchs du cœur.
3. Puis le cas 2 (`exec`) : un exemple de bout en bout en Tcl pur pour prouver la
   faisabilité — une commande `tube` qui prend les étapes en listes (sans changer le
   parseur), avec `chan pipe`, une étape `#!tcl` en coroutine, le `tee`, `@result` et
   `type check` ; puis le texte de la TIP 1.
