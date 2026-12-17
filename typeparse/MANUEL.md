# Manuel des types annotés — chapitres

> **Remplacé par la documentation complète `doc/ANNOTATIONS.fr.md`** (et ses traductions `doc/ANNOTATIONS.{en,de,nl,es,pt,it}.md`). Ce fichier et les `MANUAL.*.md` restent pour l'historique.

*(Ce fichier accueille les chapitres du manuel au fur et à mesure ; les notes
de patch restent dans `noyau/LISEZMOI.md`.)*

*Traductions / translations : `MANUAL.en.md`, `MANUAL.de.md`, `MANUAL.nl.md`,
`MANUAL.es.md`, `MANUAL.pt.md`, `MANUAL.it.md`.*

## Dict et produit : deux façons de parler d'une structure

Pour qui vient du C : une **liste** Tcl est un tableau, un **dict** est une
structure à clés libres, un **type produit** est une `struct` déclarée. Les
deux derniers se ressemblent beaucoup, et on passe souvent de l'un à l'autre.

```tcl
type def pt     {{string}nom = "?"; {int}age ?= 0}     ;# produit
type def fiche  {dict(nom, age?=0).string}              ;# dict typé
```

### Ce qu'ils ont en commun

| | produit `pt` | dict `fiche` |
|---|---|---|
| construction par nom | `set {pt}a {nom}Jean {age}12` ou `set {pt}a(nom,age) Jean 12` | `set {fiche}e nom Jean` |
| accès à un champ | `$a(nom)` | `dict get $e nom`, `$e(nom)` |
| défaut d'un champ/clé | `age ?= 0` (ou `=`) | `age?=0` |
| champ inconnu | `unknown field "zz" in pt` | `key "zz" is not allowed in fiche` |
| valeur sérialisée | liste Tcl | liste Tcl clé/valeur |

L'écriture du défaut est la même : `?=` s'emploie dans les deux cas, et un
défaut peut être un littéral, `[script]` (calculé à chaque construction) ou
`$variable`. Dans un produit, l'ancien `=` reste accepté.

### Ce qui les distingue

* **Champs présents.** Dans un produit, tous les champs existent toujours :
  un champ omis prend son défaut, et un champ sans défaut doit être donné
  (`field "x" of pt has no value and no default`). Dans un dict, une clé
  sans `?` est obligatoire (`key "nom" is missing in fiche`) et une clé
  marquée `?` peut être absente.
* **Ordre.** Un produit a des champs ordonnés ; il se construit aussi en
  **positionnel** (`set {pt}b Jean 12`, comme l'initialisation d'une struct
  C). Un dict n'a pas de forme positionnelle.
* **Un seul champ.** Un produit accepte l'étiquette `{/champ}` :
  `set {pt}c {/nom}Jean` fixe `nom`, les autres champs prennent leur
  défaut (`Jean 0`).
* **Types des champs.** Chaque champ d'un produit a son propre type
  (`{string}nom; {int}age`) ; un `dict(...)` en a un seul pour toutes les
  valeurs (`.string`).
* **Taille.** Un produit a un nombre fixe de champs, fixé à la définition.

### Nommer les champs : étiquettes ou chemin (plus de nom/valeur nue)

La forme nom/valeur nue (`set {pt}a nom Jean age 12`) est **supprimée** : elle
se confondait avec le positionnel dès que *n* arguments valaient pour *n*
champs. Un produit se construit maintenant de trois façons, sans rien deviner :

* **positionnel** : autant de valeurs que de champs, dans l'ordre
  (`set {pt}b Jean 12`) ;
* **étiquettes de champ** : `set {pt}a {/age}12 {/nom}Jean`. L'étiquette
  s'écrit `{/nom}` (v18a ; avant : `{nom:}`, refusé désormais avec un message
  qui donne la nouvelle écriture). La barre la distingue de tout type : un
  nom de champ ou de variante peut aussi être un nom de type. Là où un type
  est attendu, la barre peut s'omettre (`set {pt}a {age}12 {nom}Jean`,
  `return {ok}$r`) : les membres du type attendu passent d'abord ; un type
  global du même nom qui désigne autre chose rend l'écriture ambiguë, et le
  message demande `{/nom}`. Ordre libre, les
  champs omis prennent leur défaut. **Tout ou rien** : mélanger étiquettes et
  valeurs positionnelles est une erreur (`can't mix values named by a field
  label ({/field}value) …`), une étiquette inconnue aussi
  (`unknown field "taille" in pt`). Une valeur qui porte son étiquette en
  variable compte (`set v {/age}12; set {pt}a {/nom}Jean $v`) ;
* **chemin** : `set {pt}a(age,nom) 12 Jean`, utile quand les noms sont
  calculés ou les valeurs entre accolades.

Le dict, lui, garde sa forme clé/valeur : un dict n'a pas de forme positionnelle.

### Choisir

* Un ensemble de champs **connu et stable**, avec des types variés : produit.
* Des clés **libres ou facultatives**, de même type : dict.
* Un format avec plusieurs formes possibles (PNG, GIF…) : une **somme**
  de produits (voir `exemples/png_somme.tcl`).

## Le type constant `{"n"}` (13 décembre)

Un littéral entre guillemets, là où un type est attendu, est le type dont la seule valeur est
ce littéral, comme `"nil"` dans une somme. Dans un produit, il sert d'étiquette : une union de
produits qui commencent par des constantes différentes est disjointe, la variante se lit sur
la valeur.

    type def forme {{{"c"}k; {double}r}cercle | {{"r"}k; {double}l; {double}h}rect}
    type get [type cast forme {c 2.0}]        ;# forme/cercle
    set {forme/cercle}f {/r}2.0               ;# c 2.0 : un champ constant omis prend sa valeur
    set f(k) r                                ;# value "r" is not "c" (a constant)

## Le verbe : `{verb}`, un préfixe de commande (13 décembre)

Un rappel (`after`, `trace`, `lsort -command`, une option `-command`) est un **préfixe de
commande** : le verbe et ses premiers arguments, que celui qui le reçoit complète par les
siens. Le type réservé `verb` le vérifie **à l'entrée** :

* le verbe existe (sinon : `verb "rien" is not a command (in ::)`) ; un nom déjà
  pleinement qualifié qui n'existe pas encore (une procédure définie plus loin) est
  accepté, variante `unresolved`, et vérifié à l'appel ;
* il est **qualifié** dans l'espace de noms de celui qui l'écrit (pour un paramètre :
  l'appelant) : `tic` écrit dans `::minuterie` devient `::minuterie::tic` ; une lambda
  `apply {args corps}` reçoit son espace de noms ;
* son **espèce** est constatée et devient la variante : `proc`, `native`, `alias`,
  `ensemble`, `coroutine`, `object`, `import` (ce que dit `info cmdtype`), `lambda`.
  Une variante écrite la restreint : `{verb/coroutine}g` refuse une procédure.

```tcl
proc toutes {{int}ms; {verb}rappel} { after $ms $rappel }
namespace eval minuterie { toutes 1000 tic }      ;# ::minuterie::tic, vérifié ici
set {verb}f {lsearch -exact}                      ;# {::lsearch -exact}, verb/native
call {*}$f $L b                                   ;# le compléter : un appel command/l
lappend f $L                                      ;# reste un verbe (relu)
```

**La signature attendue : `verb(signature, retour)`.** La signature dit ce que le receveur
ajoutera, écrite comme celle d'une procédure : un produit, la liste typée d'une procédure
typée, ou une liste, les arguments d'un `proc` ordinaire ; le retour est optionnel. Elle se
compare à la cible **dès l'entrée** : les mots du préfixe remplissent ses premiers
paramètres, le reste doit recevoir les arguments de la signature (nombre, défauts, `args`) ;
pour une cible typée, chaque type doit entrer dans le paramètre (sinon refus, sauf conversion
`type convert` déclarée) et son retour dans le retour attendu. Un alias se suit jusqu'à sa
cible ; une lambda donne son arité ; une commande C, un ensemble, une coroutine attendent
l'appel.

```tcl
type def comparateur {verb({{string}a; {string}b}, int)}
proc trier {{comparateur}cmp; {list}L} { lsort -command $cmp $L }
proc {int}cmpI {{int}a; {int}b} {expr {$a - $b}}
trier cmpI $L        ;# verb ::cmpI: argument 1 of the signature (a, string) does not
                     ;# enter parameter "a" (int)
set {verb({x y})}f {trois X}   ;# trois {x a b} : le préfixe donne x, restent a b
```

**Les facilités des signatures typées.** La comparaison suit la lecture des arguments d'une
procédure typée : un variadique n'importe où (`{T}args...`, au moins une répétition sans
`?=`, de la taille du produit `T`), avec les fixes d'avant et d'après comme dans TIP 288 ;
un lien `{var.T}n` : la signature le dit de même, `{var.U}x` (le receveur passe un nom de
variable ; `U` doit entrer dans `T`), une valeur pour un lien ou un nom pour un paramètre
typé sont refusés ; une signature peut avoir des défauts (`{string}b ?= x` : le receveur
peut l'omettre, la cible doit accepter chaque nombre), pas d'options (le receveur ne donne
que des positionnels). Une procédure typée qui a des options reçoit `--` après les options
de son préfixe (`cmpO` devient `::cmpO --`) : une valeur `-no` ajoutée par `lsort` n'est
jamais lue comme `-nocase`. Un retour déplié (`proc {{*}point}v`) rend des données sans
type : il compte comme non déclaré, et le contrat le vérifie et le rend en `point`.

**Les mots du préfixe et les ensembles (14 décembre).** Les mots que le préfixe donne
lui-même se vérifient aussi, dès l'entrée, contre les paramètres qu'ils remplissent, avec
ou sans signature : `{cmpDecale abc}` est refusé si `d` est un `int` (« prefix word 1
("abc") does not fit parameter "d" »), et un mot qui entre est rangé typé (la cible ne le
revérifie pas à chaque appel). Les mots d'un alias comptent de même. Un ensemble est suivi
par sa sous-commande (`{string lenght}` : « unknown subcommand ») jusqu'à la commande visée,
dont les paramètres et la signature se vérifient (`{monens carre}`). Un verbe se range dans
un verbe d'une autre signature (ou sans) en étant relu contre elle.

Compléter un verbe sous contrat (`lappend f abc`) est une application partielle : le mot
ajouté est le premier argument de la signature, vérifié avec elle à l'appel. Le verbe
complété n'a plus la signature d'origine (`set {comparateur}g $f` est refusé), mais il entre
dans un verbe d'un argument de moins (`type def unaire {verb({{string}b}, int)}`).

**Le contrat à l'appel.** Ce que l'entrée n'a pas pu prouver (un retour attendu que la
cible ne déclare pas, un argument typé par la signature qu'elle ne type pas, une commande C)
est vérifié à chaque appel : le préfixe certifié passe alors par
`::tcl::verb::call SIGNATURE RETOUR PRÉFIXE`, qui lit les arguments ajoutés dans leurs types,
appelle la cible (sans cadre de plus) et vérifie son retour. C'est un préfixe ordinaire :
`lsort -command`, `after`, `trace`, `{*}$f` l'appellent sans le savoir, et `set c` montre ce
que montre `$c`. Une cible prouvée à l'entrée (une procédure typée) garde son préfixe tel
quel ; relu, un préfixe sous contrat n'est pas enveloppé deux fois.

```tcl
set {comparateur}c cmpLen   ;# ::tcl::verb::call {{string}a; {string}b} int ::cmpLen
proc mauvais {a b} {return abc}
set {comparateur}m mauvais
lsort -command $m $L        ;# verb ::mauvais returned "abc": expected integer but got "abc"
```

Un verbe complété (`lappend f x`, ou `lsort -command` qui ajoute ses arguments pour
l'appeler) perd sa signature : il redevient un `verb` tout court.

## Une valeur typée est un certificat ; les types récursifs

Une valeur qui a reçu un type a été vérifiée à ce moment-là, et une valeur Tcl ne change pas :
quand elle entre dans une valeur du même type (un champ, un élément, la suite d'une cellule),
elle n'est pas revérifiée. Une liste chaînée bâtie cellule par cellule coûte donc une
vérification par cellule, pas une par cellule et par élément de la queue :

    type def linkCell { "fin" | { {dict}data; {linkCell}next }cell }
    set {linkCell}c fin
    foreach d $donnees { set {linkCell}c [list $d $c] }   ;# linéaire

Une variante imposée (`{linkCell/fin}x`) et un autre type de même forme restent vérifiés. Une
note qui nomme un type n'est pas un certificat.

Lire les membres : un chemin écrit dans le code (`$c(cell.data)`, `$c(cell.next.cell.data)`)
descend d'autant de pas ; un chemin calculé dans une variable reste une clé (`$c($p)` ne
découpe pas `$p`). Pour la cellule de rang *n*, on marche : `set c $c(cell.next)`, *n* fois.
Voir `exemples/linklist/`.

## Le lien : `{&}` et les listes à pointeurs

`{&}MOT` donne l'adresse de ce que `$MOT` lirait, sans suivre le lien :

    {&}x                 ;# le lien vers x            (&x)
    {&}P(cell.next)      ;# le pointeur rangé dans next (p->next)
    {&}$n                ;# le lien vers la variable nommée par n
    set P(cell.next) {&}X     ;# rattache next à X      (p->next = &x)
    set P(cell.next) $v       ;# écrit dans la cellule visée (*p->next = v)
    set P(cell.next) ::X      ;# refusé : une chaîne nue de la forme d'un lien

Un lien gardé dans une variable garde son type : `set q {&}P(cell.next); set R(cell.next) $q`
rattache. Passage par référence : `incr2 {&}compteur` pour un paramètre `{var.int}x`. Sur le mot
de commande, `{&}` reste l'annotation de la commande (`{&}exec`, en arrière-plan) ; dans `call`,
écrire `"&"exec`. Exemple complet : `exemples/linklist/pointeurs.tcl`.

## Déplier une structure récursive : `type unfold`

    type unfold VALEUR CHEMIN ?PROJECTION?

suit `CHEMIN` en C, de valeur en valeur, jusqu'à la variante de fin (`"fin"`, `"Fin"`), et rend
une liste Tcl ordinaire : les valeurs rencontrées, ou leur `PROJECTION` (le contenu, sans
type : une liste prête pour `lsearch`, `lmap`, `lsort`). Les liens sont suivis ; `VALEUR` peut
être un lien (la tête d'une liste à pointeurs). Un cycle de liens est une erreur.

    type unfold [plist first $L] cell.next cell.data    ;# les données d'une liste à pointeurs
    type unfold $H(first) cell.next cell.data            ;# celles d'une liste en valeur

Sur 10 000 cellules : environ 0,07 µs par pas, contre 1 à 1,5 µs pour une boucle Tcl qui
suit `$v(cell.next)`. Un chemin de un ou deux pas (`champ`, `variante.champ`) prend la voie
rapide ; un chemin plus long passe par la lecture de chemin générale (un cycle n'y est
reconnu qu'au-delà de 2²⁴ pas).

## Bâtir par lots : `type fold`

    type fold S/v NEXT ITEMS TAIL ?-into NS?

l'inverse de `type unfold` : bâtit en C, depuis la fin de `ITEMS`, une chaîne de cellules de la
variante `v` (un produit) ; le champ `NEXT` de chacune reçoit la suite, `TAIL` pour la dernière ;
les autres champs, l'élément (un seul autre champ) ou ses éléments.

    type fold linkCell/cell next {{k 1} {k 2}} fin          ;# une valeur
    type fold plink/cell next {a b c} {&}${L}::FIN -into $L ;# des cellules-variables

Avec `-into NS`, chaque cellule est une variable typée neuve `NS::c<k>` (`k` pris dans
`NS::id`), `NEXT` un lien, `TAIL` un lien (`{&}…`) ; le résultat est le lien vers la tête. Les
paquets de `exemples/linklist/` s'en servent : `plist prepend $L a b c`, `plist insertAfter $L $c
x y`, et `linklist` pour refaire le début d'une liste en valeur.

## Les arènes et le balayage : `type sweep`

Une structure à liens multiples (un graphe, un arbre avec liens vers le parent) range ses
nœuds dans une **arène** : un espace de noms qui les contient tous et meurt avec eux. Le plus
naturel est l'espace d'un objet TclOO : `destroy` libère tout (`exemples/graphe/graphe.tcl`).
Quand des nœuds deviennent inaccessibles au fil du temps, on balaie :

    type sweep ARÈNE RACINES

marque les variables de l'arène atteintes depuis `RACINES` (des liens `{&}…` ou des noms
relatifs à l'arène) en suivant tous les liens `var`, à toute profondeur dans les valeurs
(produits, sommes, listes, dicts), puis supprime les variables **typées** de l'arène non
atteintes ; une variable non typée (un compteur) reste. Les cycles inaccessibles partent
aussi, ce qu'un compte de références ne ferait pas. Les liens qui sortent de l'arène ne sont
pas suivis. Rend le nombre de variables supprimées ; un lien vers un nœud balayé échoue à la
lecture (« no such variable »).

    g edge $a $b; g edge $b $c; g edge $c $a     ;# un cycle
    g root $a
    g unedge $a $b                               ;# b et c ne sont plus atteints
    g sweep                                      ;# → 2

## Types restreints par un prédicat : `T((expression))`

Un prédicat restreint un type aux valeurs pour lesquelles une expression est
vraie. Il s'écrit comme dernier argument du type, entre parenthèses : c'est
la forme expression de TIP 759, et `$` seul y désigne la valeur.

```tcl
type def pair     int(($%2==0))                   ;# les entiers pairs
type def pct      {double((0 <= $ && $ <= 100))}
set {int(u,8,($%2==0))}b 200                      ;# un octet pair, en ligne
set {string(($ ne ""))}nom Jean                   ;# une chaîne non vide
set {string(([string length $] < 9))}code ABC     ;# une commande, aussi
proc moitie {{pair}n} {expr {$n/2}}
set {list.pair}L 2 4 6                            ;# chaque élément
```

* **Un visa, vérifié à l'entrée.** Le prédicat est évalué quand une valeur
  entre dans le type : `set {T}x`, un paramètre, `type cast`, une écriture
  par chemin (`set L(1) 3`, `lset`, une tranche), `incr`, la construction
  d'une liste, `type repeat`, le résultat typé de `type map`. Une valeur
  déjà de ce type y entre telle quelle : elle a son visa.
* **Sans cast.** Un `{int}6` entre dans `{pair}` si le prédicat est vrai ;
  un `pair` entre partout où l'on attend un `int`.
* **L'état peut varier.** Le prédicat peut lire des variables qualifiées :
  `int(($ < $::max))`. La valeur certifie que la condition était vraie à
  son entrée ; elle garde son type si `::max` change. Une variable non
  qualifiée est refusée à la définition : elle serait lue dans le cadre,
  quel qu'il soit, qui vérifie la valeur.
* **Rien à modifier.** Le prédicat ne doit rien changer (comme `assert` en
  C) : il n'est pas évalué en mode `off`, et une valeur qui a le visa n'est
  pas revérifiée. Un prédicat qui écrit donnerait un programme différent
  selon le mode.
* **Le type restreint d'abord.** `int(u,8,($%2==0))` refuse 300 parce
  qu'il ne tient pas dans un octet, 201 parce qu'il est impair. Les cases
  (listes compactes) gardent la représentation du type restreint.
* **Rapide quand c'est numérique.** Un prédicat qui ne lit que la valeur,
  des nombres et des variables qualifiées numériques est calculé sans
  interpréteur (environ 30 ns par valeur) ; sinon il passe par `expr`,
  la valeur y étant écrite en littéral.
* **Les prédicats s'empilent.** `type def pos2 {pair(($ > 0))}` : pair,
  puis positif.
* **Limite.** Un prédicat sur une liste entière (`list(($ ne {}))`) n'est
  pas encore accepté : on restreint chaque élément, `list.int(($ > 0))`.

Message : `value "3" is not of type pair: ($%2==0) is false`, code
`TCL TYPE PRED`. Test : `t133_predicats.tcl`.

## bitarray : un entier dont on lit les bits

`bitarray(n, ordre)` est un entier de n bits (0 ≤ v < 2^n). L'ordre dit d'où
part l'indice 0 :

| | `lsb0` (défaut) | `msb0` |
|---|---|---|
| bit d'indice 0 | celui de DROITE (`1 << 0`) | celui de GAUCHE |
| usage | registres, masques, C | schémas de protocoles (RFC) |
| indice d'un bit si la largeur change | inchangé | décalé |

Prenons l'octet `0xB2`, écrit `10110010` :

    set {bitarray(8)}b 0xB2
    set {bitarray(8,msb0)}c 0xB2
    lmap i {0 1 2 3 4 5 6 7} {set b($i)}   ;# 0 1 0 0 1 1 0 1   (lsb0)
    lmap i {0 1 2 3 4 5 6 7} {set c($i)}   ;# 1 0 1 1 0 0 1 0   (msb0)

**Lecture.** `$b(i)` donne le bit (0 ou 1). `$b(i:j)` donne les bits i à j
comme UN entier, typé `bitarray(j-i+1, ordre)` : `$b(1:4)` vaut 9 pour lsb0 ;
`$c(0:3)` vaut 11 pour msb0 (les quatre bits de gauche, `1011`).

**Écriture.** `set b(0) 1`, `set b(4:7) 0`. Dans `expr`, une tranche
s'écrit entre guillemets, car le `:` appartient à l'analyseur de `expr` :
`expr {"b(1:2)" = 3}`. Une valeur qui ne tient pas dans les bits visés est
refusée.

**Tranches à pas.** `début:fin:pas`, à la Python, la fin restant incluse
comme partout en Tcl ; chaque partie peut manquer (`:fin`, `début:`,
`::pas` ; début 0, fin `end`, pas 1). Avec un pas, la tranche est une
sélection de bits : `$b(0:6:2)` rend les bits 0, 2, 4, 6 en un
`bitarray(4, ordre)` ; `set b(1::3) 1` met à 1 tous les bits choisis (0 ou
1 vaut pour tous), une liste `{1 0 1 1}` les donne un par un, un
`bitarray` de la bonne largeur sert de motif. Le crible d'Ératosthène :

    for {set i 2} {$i*$i < $N} {incr i} {
        if {!$b($i)} {set b([expr {$i*$i}]::$i) 1}
    }

Les listes ont les mêmes tranches : `$L(0:end:2)`, `$L(::-1)` (le pas
négatif retourne, en lecture), `set L(1::2) 0` (une valeur pour tous),
`set L(::4) 7 8` (une par élément ; la longueur ne change pas). Une liste
compacte ou un grand bitarray tenu par la seule variable est écrit sur
place.

**Fenêtres.** `(d0,d1,...):fin:pas` : une colonne par début, toutes
avançant du même pas ; la fin donnée borne le premier début, et on ne
garde que les fenêtres complètes (aucune colonne ne sort de la liste). Sur
une polyligne plate `x1 y1 x2 y2 ...` :

    $pl((0,1)::2)            ;# deux colonnes : les x, les y
    $pl((0,1,2,3)::2)        ;# x[i] y[i] x[i+1] y[i+1], pour chaque i
    type map -sum {x0 y0 x1 y1} $pl((0,1,2,3)::2) {($x0*$y1 - $x1*$y0)}
    set out((0,1)::2) $X $Y  ;# réentrelace deux colonnes

Les débuts sont des index simples (entier, `end-k`, ou une valeur
substituée : `$P(($i,2)::3)`). Une fenêtre d'un seul tour se lit comme une
tranche d'un élément (`$L((5,6)::2)` rend `5.0 6.0`). En écriture, une
valeur par colonne : une liste de la longueur de la colonne, ou une valeur
pour tous. Un index entièrement substitué reste un nom entier (`set s
1:3; $L($s)` cherche l'élément `1:3`) : une valeur ne fait pas de la
syntaxe de chemin.

**Vues.** Une tranche à pas d'une liste typée de scalaires n'est pas
copiée : c'est une *vue* (la liste de base, un début, un pas, un nombre),
en cases comme en objets. Pour une liste d'objets, la base est tenue par
une copie qui partage son stockage (comme `lrange` dans Tcl 9) : ni la
tranche ni sa libération ne touchent les éléments. `type map` lit une vue
directement dans sa base ; `llength`, `lindex` la lisent sans la défaire ;
les autres commandes la voient comme une liste (faite une fois, à la
demande). Une vue ne change pas quand la base change. `TCL_TYPE_NOVIEW=1`
fait des copies, pour comparer. Écrire des colonnes typées du type des
éléments (`set L(::2) $X`, `set L((0,1)::2) $X $Y`) dans une liste de
nombres (ou de `num`) tenue par la seule variable se fait sur place, sans
revérifier les éléments.

**Deux ordres, deux types.** `bitarray(8,lsb0)` et `bitarray(8,msb0)` ne se
mélangent pas : affecter l'un à l'autre est un `type mismatch`. Le défaut
`bitarray(8)` est `bitarray(8,lsb0)`.

**Fonctions.** `popcount(x)` : nombre de bits à 1 ; `bitlen(x)` : largeur d'un
bitarray, sinon nombre de bits de l'entier.

**Dans les autres types.** Un champ de produit (`{bitarray(8)}flags`), un
élément de liste (`list.bitarray(4)`) ou une variable de procédure sont des
bitarray comme les autres : `set r(flags.7) 1`, `set L(2.3)`.

**Cela ressemble à un dict ?** Non : pas de clés ni de champs, un seul entier.
Pour décrire les champs d'un en-tête binaire, on combine un produit de
bitarray (voir le chapitre précédent).

Exemples complets : `exemples/bitarray_exemples.tcl` (octet « packed » d'un
GIF et drapeaux TCP en `msb0`, permissions Unix en `lsb0`).

## type deref : prendre un instantané des liens

Un lien `var` contient le NOM d'une variable et suit sa valeur à chaque
lecture. `type deref` remplace chaque lien par la valeur qu'a la variable À
CET INSTANT : le résultat ne change plus ensuite.

    set A 1;  set B 2;  set C 3
    set {list.var.int}refs A B C
    set v [type deref $refs]            ;# 1 2 3   (list.int)
    set B 20
    puts $refs(1)                       ;# 20  : le lien suit B
    puts $v                             ;# 1 2 3 : l'instantané est figé

* Le résultat a le type « sans les liens » : `list.var.int` devient
  `list.int`, et se manipule comme n'importe quelle liste d'entiers.
* Une variable manquante arrête tout par une erreur qui nomme la case :
  `type deref: at 2: can't read "::C": no such variable`. Il n'y a pas de
  résultat partiel et la valeur d'origine n'est pas touchée.
* Un seul niveau est suivi : si une variable visée contient elle-même des
  liens, ils sont conservés ; un second `type deref` les suit.
* Marche dans les listes, dicts, produits et SOMMES, imbriqués ou non, et
  dans les types RÉCURSIFS (arbres comme `tree(var)`). La variante d'une
  somme est conservée.
* Les graphes se traitent par niveaux : si les voisins d'un nœud sont des
  liens (`{list.var.node}next`), `type deref` donne le nœud avec ses voisins
  remplacés par leurs valeurs, qui contiennent encore des liens ; un second
  `type deref` descend d'un niveau. Un cycle ne fait donc jamais boucler.
* Le type du résultat est un type propre, nommé `deref(<type d'origine>)`
  (`deref(tree(var))`, `deref(mix)`), calculé une fois puis réutilisé : deux
  instantanés du même type ont le même type.

    type def mix {{int}a, {var.int}b, {string}s}
    set {mix}s1 {/b}A
    type get [type deref $s1]           ;# deref(mix).b

    set {tree(var)}T A {{B {}} {C {}}}  ;# arbre dont les valeurs sont des liens
    set d [type deref $T]               ;# 1 {{2 {}} {3 {}}}
    puts $d(children.0.value)           ;# 2

See also `MANUAL-deref.md` (English): the `var` link type and `type deref`, with examples in `exemples/deref_manual.tcl`.

## Somme et `union` du C : à ne pas confondre

Pour qui vient du C : une **somme** (`{{A}x, {B}y}`) ressemble à une `union`, mais ce n'est
pas la même chose.

| | `union` du C | somme |
|---|---|---|
| ce qu'elle contient | les **mêmes octets**, lus de plusieurs façons | **une seule** variante, qui porte son nom |
| qui sait laquelle est valide | personne : le programmeur doit le savoir | la valeur elle-même (`type get` donne `S/x`) |
| lire la mauvaise variante | permis, on lit des octets quelconques | impossible : on accède à la variante qu'on a |
| taille dans un fichier | celle de la plus grande vue | celle de la variante choisie |
| choix de la variante | aucun, il n'y en a pas | par un champ déjà lu (`S($tag)`) ou par son nom (`S(x)`) |

Conséquences :
* Il n'y a **pas d'`union` du C dans ce modèle**, volontairement : on garde les garde-fous.
  Une somme ne peut pas être lue « de travers ». Sa variante est une **métadonnée**, comme son
  type (v17z) : la valeur est la charge seule, `type get` donne `S/x`, et rien n'est deviné
  (voir ci-dessous). L'**union** `{A}x | {B}y` n'est pas non plus une union C : elle accepte une
  valeur de l'une des formes, ses alternatives doivent être disjointes, et la valeur montre
  elle-même laquelle elle est.
* Quand le format ne dit pas quelle variante est valide (la `Tcl_ObjInternalRep` de Tcl, dont
  le discriminant est l'adresse `typePtr`, extérieure à l'union), on choisit la variante
  **à l'appel** : `Tcl_ObjAs(twoPtrValue)` (voir `exemples/tcl_obj.tcl`). C'est l'appelant qui
  sait, comme en C, mais le type reste vérifié.
* Une somme dont plusieurs variantes ont la **même forme** n'est pas ambiguë dès que la variante
  est choisie par son nom (`S(y)`) : il n'y a plus rien à deviner.

### La variante, une métadonnée (v17z)

    type def S {{int}i, {string}s}
    set {S}v {/s}5            ;# la valeur est 5, type get $v donne S/s
    expr {$v * 2}             ;# 10 : une somme se lit comme sa variante
    set {S}w abc              ;# une seule variante l'accepte : S/s
    set {S}w 5                ;# erreur : fits variants i and s of S: write {/i}5

* **La valeur est la charge.** La variante suit la valeur comme son type (copies, arguments,
  retours, éléments de liste, champs) ; `$v(i)` lit la charge en vérifiant la variante.
* **Rien n'est deviné.** Une valeur nue n'est déduite que si une seule variante l'accepte ; un
  littéral (`"auto"`) se reconnaît toujours. Sinon, une erreur montre l'étiquette (`{/i}5`) ou
  le chemin (`set v(i) 5`). Rien n'est collant non plus : `set v 8` sur un `S/s` redéduit.
  (La règle « la plus stricte gagne » reste celle des unions, donc de `num`.)
* **Égalité en valeur, identité par les types.** `eq`, `==`, les clés de dict comparent la
  valeur : `{/i}5` et `{/s}5` sont égaux. `type eq $a $b` compare les types seuls, variante
  comprise (ni la valeur ni les notes) :

      if {![type eq $a $b]} {set b [type cast [type get $a] $b]}   ;# fahrenheit -> celsius
      expr {$a + $b}

* **Par la chaîne.** Hors de l'interpréteur (fichier, socket, C), la variante se perd comme le
  type ; relue, une valeur ambiguë est une erreur. `type canonic` écrit la variante quand la
  chaîne ne la dit pas (`{S/s}5`, et `{/s}5` pour un élément d'une structure :
  `{list.S}{{{/s}5} 6 x}`), `type parse` la relit.
* **Variantes et littéraux.** Une variante nommée porte une charge et s'atteint par un chemin ;
  un littéral est sa propre valeur (`type get` d'un littéral donne le type seul, `M`).

| commande | rend |
|---|---|
| `type variant $v` | la variante nommée de la valeur ; vide pour un littéral |
| `type variant $v NAME` | la même charge sous la variante NAME (réétiqueter ; convertir, c'est `type cast S/NAME $v`) |
| `type variant -of T ?NAME?` | les variantes nommées de T, ou le type de la charge de NAME |
| `type literal -of T` | les littéraux de T (les valeurs permises d'une énumération) |
| `type is {sum?}T`, `{enum?}T` | une somme ; une énumération (que des littéraux). Pour une valeur : `type is {sum?}[type get $v]` |

* (v18b) Une somme placée dans la charge d'une autre (`opt(S)`) garde la variante intérieure :
  voir « La variante, un type ».

### Membres : `{/nom}` et `X/m` (v18a)

Un champ d'un produit et une variante d'une somme sont des **membres** de leur type. Ils
s'écrivent tous avec la barre `/`, qu'on parle d'une valeur ou d'un type :

| écriture | sens |
|---|---|
| `{/nom}valeur` | étiquette : la valeur va au champ ou à la variante `nom` du constructeur qui la lit |
| `{nom}valeur` | la même chose là où un type est attendu, sauf si un type global `nom` désigne autre chose (erreur : écrire `{/nom}`) |
| `{S/v}valeur` | la forme absolue, admise partout où `{/v}` l'est (`return {S/v}$x` dans une procédure `{S}`) |
| `P/f` | le type du champ `f` du produit `P` (`type def point/x` → `double`) |
| `S/v` | la variante `v` de la somme `S` : `{temp/celsius}4`, `type cast temp/fahrenheit $t`, `type get` |
| `x is S/v` | dans `expr` : la variable `x` est une valeur de `S`, de variante `v` |
| `(r = val) is S/v` | (v18c) l'affectation désigne sa variable : `r` reçoit la valeur, puis est testée |
| `((a,b) = $Z) is T` | (v18d) une affectation par tuple : la valeur affectée est testée |

    type def temp {{double}celsius, {double}fahrenheit}
    set {temp}t {/celsius}50        ;# type get $t -> temp/celsius
    set {temp/celsius}u 4           ;# la même chose, par le type
    expr {t is temp/celsius}        ;# 1

* **Pourquoi la barre.** `.` compose les types (`list.int`) et `:` sépare les espaces de noms
  (`::geo::point`) : ni l'un ni l'autre ne pouvait aussi désigner un membre sans risque de
  collision. `/` n'entre dans aucun nom de type ; un membre ne se confond donc jamais avec un
  type, et un nom de variante peut être aussi un nom de type (`{{int}int, {string}string}` :
  `{/int}5`, `V/string`).
* **Une seule écriture pour l'étiquette et le type** : `set {temp}t {/celsius}50` et
  `set {temp/celsius}t 50` disent la même chose, l'une du côté de la valeur, l'autre du côté
  du type.
* **Anciennes écritures refusées**, avec la nouvelle dans le message : `{nom:}` donne
  `label {nom:} is now written {/nom}`, `S.v` donne
  `a variant of a type is now written with "/": S/v`.
* Les **chemins** ne changent pas : `$p(x)`, `set {rect}R(A.x, A.y) …` (le point y imbrique).

**Tester un résultat (v18c).** À gauche de `is` il y a toujours une variable (comme à gauche
de `=` dans la TIP 759) ; une affectation entre parenthèses la désigne, comme une lvalue de
C++ :

    type def result {{string}ok, {string}err}
    proc {result}ouvrir {fn} {
        if {[catch {open $fn} fh]} { return {/err}$fh }
        return {/ok}$fh
    }
    if {(r = [ouvrir $fn]) is result/ok} { read $r } else { puts "erreur : $r" }
    if {(r is result = [ouvrir $fn]) is result/ok} { ... }   ;# déclaration, même chose

Une affectation par tuple désigne plusieurs variables : devant `is`, c'est la **valeur
affectée** qui est testée (v18d) ; sans parenthèses, la forme est ambiguë et refusée :

    if {((re,im) = $Z) is Complex} { ... }      ;# Z est-il un Complex ? re, im posés
    expr {(a,b) = Z is Complex}                 ;# erreur : ambiguous ... write ((a,b) = $Z)
                                                ;#   is T, or Z is T = (a,b)
    expr {Z is Complex = (a,b)}                 ;# la déclaration, dans l'autre sens

`[type get $r] is …` ne marche pas : la chaîne `result/ok` serait lue comme un nom de
variable (`is` rend alors 0).

### La variante, un type (v18b)

Une somme est une collection de types alternatifs : chaque variante est un **type**, `S/v`,
la somme `S` restreinte à sa variante `v`. C'est un sous-type de `S`.

    type def temp   {{double}celsius, {double}fahrenheit}
    type def mesure {{temp}some, "none"}

    set {temp/celsius}u 4            ;# u n'accepte que des celsius
    set u 5                          ;# 5.0, temp/celsius : rien d'ambigu
    set u [type cast temp/fahrenheit 9]   ;# erreur : is temp/fahrenheit, not temp/celsius
    proc f {{temp/celsius}x} {...}   ;# un argument, un retour, un champ, un élément
    set {list.temp/celsius}L 1 2 3   ;# list.(temp/celsius) : la barre lie plus fort que le point

* **Sous-type.** Une valeur de `temp/celsius` entre telle quelle là où l'on attend un `temp`
  (elle y reste celsius). Une valeur de `temp` n'entre dans `temp/celsius` que si sa variante
  est celsius ; convertir reste un cast écrit, qui passe par la règle
  (`type convert temp/fahrenheit temp/celsius …`). `type include temp temp/celsius` vaut 1,
  l'inverse 0 ; `type eq` compare le type entier, chaîne comprise.
* **Chaînes.** `mesure/some/celsius` : la variante celsius de la charge de `some`. Une
  variable, un argument, un élément de ce type n'accepte que cela.
* **Sommes imbriquées.** La charge garde sa variante : `set {mesure}m {/some}$t` (t un
  celsius) donne `mesure/some/celsius`, `$m(some)` rend le `temp/celsius`. Les étiquettes
  s'enchaînent : `{/some/fahrenheit}7`, `return {/some/celsius}3`. `type canonic` écrit la
  chaîne (`{mesure/some/fahrenheit}7.0` ; dans une liste, l'étiquette en chaîne
  `{list.mesure}{{{/some/celsius}1.0} none}`, v18e), `type parse` la relit ;
  `x is mesure/some/celsius` la vérifie. (C'était la limite connue de la v17z.)
* **Littéraux.** Un littéral est une variante à valeur unique, comme le serait
  `{string(($ eq "none"))}none` : `type get` d'un `none` donne `mesure/none`, `x is
  opt(int)/none` marche, une énumération `{"on", "off"}` donne `onoff/on`. Un littéral qui
  n'est pas un nom s'écrit entre guillemets : `binop/"+"`, `pi/"3.14159"`.
  `type variant $v` rend son nom (`auto`, v18e), et `type variant $v auto` le choisit si la
  valeur est bien `auto`. `type literal -of` et `type variant -of` restent distincts.
* **Un nom pour une variante** : `type def chaud temp/celsius` ; `type get` dit `chaud`,
  `type def chaud` dit `temp/celsius`, une valeur fahrenheit est refusée.
* **`is` et les types.** À gauche de `is`, une variable. Une variable absente donne 0 ; mais
  un texte qui est un type (`[type get $r] is result/ok`) est une erreur qui le dit
  (`"result/ok" is a type, not a variable…`), v18e.
* Les **types de champ** ne changent pas : `point/x` est le type du champ (`double`), pas un
  sous-type de `point`.

### Les requêtes de type (v18f, v18g)

Tcl ne voit que la valeur ; c'est le source qui dit où un type se vérifie. Les types sont des
**assertions** : ils refusent, ils ne changent pas un résultat. Les commandes ignorent le type
(`incr a $c` additionne deux nombres) ; seuls les constructeurs de variables (`set {T}x`, un
argument `{T}x`, `type cast`) le consultent. Pour qu'un script décide lui-même, une requête par
question :

| question | requête |
|---|---|
| cette variable est-elle de type T ? | `x is T` (dans `expr`) ; `(r = valeur) is T` |
| cette valeur peut-elle entrer dans T, et comment ? | `type match T $v` : `auto`, `cast` ou `mismatch` |
| quel est le type de cette variable (son contrat) ? | `type var x` (v18h) ; le type de sa valeur : `type get $x` |
| cette valeur est-elle de type T ? | `type is T $v` (comme `string is` : un type qui entre dans T, ou une valeur nue valide pour T) |
| ces deux valeurs ont-elles le même type ? | `type eq $a $b` (deux valeurs typées ; une valeur nue est une erreur) |
| toute valeur de T entre-t-elle dans U ? | `type include U T` (deux types ; une valeur est une erreur qui renvoie à `type is`) |

    type def mm int
    set {mm}a 1500; set c 1500
    type is mm $a        ;# 1
    type is int $a       ;# 1 : un mm est un int
    type is mm $c        ;# 1 : la chaîne nue serait un mm valide
    type eq $a $c        ;# erreur : "1500" has no type
    type include int mm  ;# 1

**`type match T $v` (v18g)** répond par un mot :

* `auto` : la valeur entre telle quelle (`set {T}x $v` et un argument `{T}x` l'acceptent) :
  le même type, un élargissement (`int(u,8)` → `int`), un nominal vers sa base, une valeur nue
  valide, un prédicat tenu (`even` d'un `int` 4), une variante vers sa somme ;
* `cast` : seul `type cast T $v` l'accepte : une règle `type convert`, une famille, une autre
  variante, une troncature (`int` d'un `double` 2.5) ;
* `mismatch` : ni l'un ni l'autre.

Les deux essais sont les chemins réels du constructeur et de `type cast` : la réponse ne les
contredit jamais. Un prédicat ou une règle sont donc évalués (ils doivent être sans effet de
bord, comme toujours) ; la valeur n'est pas modifiée.

    type def mm int; type def kg int; type def m double
    type convert mm m {{{mm}x} {expr {$x/1000.0}}}
    set {mm}a 10; set {kg}c 3
    type match mm 3      ;# auto : une valeur nue valide
    type match m $a      ;# cast : la règle mm -> m
    type match mm $c     ;# mismatch
    switch [type match [type get $a] $c] {
        auto     { incr a $c }
        cast     { incr a [type cast [type get $a] $c] }
        mismatch { error "type mismatch" }
    }

`type match` est la requête d'un script ; `type include` compare deux types sans valeur, pour
l'introspection et le code générique.

Depuis v18g, un argument `{T}x` et `type cast` suivent `set {T}x` pour les prédicats : une
valeur typée dont le type entre dans la base du prédicat (`int`, `mm` de base `int`) entre dans
`even` sans cast, le prédicat vérifié. Avant, l'argument la refusait et `type cast even $a`
répondait `unknown way to cast`.

### `type include`, `num`, `inexact` (v17z)

`type include U T` : toute valeur de T entre dans U sans cast, sans vérification qui puisse
échouer, et reste égale à elle-même (au sens de `==`). La base inclut ses raffinements, ses
nominaux et ses prédicats (`int` ⊇ `int(u,8)`, `double` ⊇ `mm`, `int` ⊇ `pair`), jamais
l'inverse ; deux nominaux sans lien ne s'incluent pas ; une somme inclut ses variantes
(`type include temp temp/celsius`) ; les listes et dicts sont covariants, les liens `var.T`
invariants ; `double` n'inclut que les entiers exacts (`int(s,32)` oui, `int` non).

`num` est intégré : une union de ses représentations, `num/int` et `num/double`, lue comme
`expr` lit un nombre (`{num}5` → `num/int`, `{num}0x10` → 16, `{num}5.0` → `num/double`).

Le passage d'un entier typé en `double` est **exact, ou une erreur** :
`set {double}x {int}9007199254740993` est refusé (2^53 + 1 n'a pas de double). L'arrondi se
demande : `type cast inexact $n`. `inexact` est un nominal de `double`, il y entre. Un texte
nu reste lu comme Tcl lit un nombre.

### Exister, être nul, ne pas exister

Ne pas confondre trois situations pour une valeur pointée par un lien (type `*(...)`, à venir) :
* **présente** : le lien désigne une valeur ;
* **présente mais nulle ou vide** : la valeur existe, elle vaut `0`, `{}` ou `""` ;
* **inexistante** : le lien est nul (offset 0, par exemple), il n'y a rien à lire.

Un défaut de champ (`= {}`) ne distingue pas les deux dernières. Une somme avec une variante
sans valeur (`{{T}some, {}none}`) les distingue. Ce n'est pas encore implémenté, voir la note
de conception.

## L'annotation, une option (v18h)

Une annotation sur une valeur est comme une **option** : elle s'adresse à la commande qui reçoit
le mot, et c'est cette commande qui décide de son sens. Une commande ne sait pas d'où vient un
objet (variable, commande, littéral : EIAS) ; elle sait si l'annotation a été écrite sur le mot
de cet appel, et le rôle de chacun de ses arguments. Sa documentation dit, argument par
argument, ce qu'elle fait de l'annotation, comme pour ses options. Six comportements types :

| comportement | sens de `{T}` | exemples |
|---|---|---|
| nom | le type de la variable (son contrat) | 1er argument de `set`, variables de `foreach`, `lassign`, paramètre `{T}x` |
| valeur construite | le type de la valeur : un type connu ; une valeur nue le prend, une valeur typée y entre telle quelle | valeur de `set`, argument typé, `x = v` et `x is T = v`, retour typé, `type {T}mot` |
| option | passée telle quelle, lue par la commande (`note get`) | paramètre non typé d'une procédure |
| conservée | gardée en note sur ce que la commande range | `list`, éléments de `lappend`, `linsert`, `lreplace`, `lset`, valeurs de `dict` |
| ignorée | expire avec la commande | `string length`, `puts` |
| étiquette | un champ, une variante | `{/nom}` |

**Dans un constructeur, une annotation donne un type, elle ne convertit jamais.**

    type def mm int; type def m double
    type convert mm m {{{mm}x} {expr {$x/1000.0}}}
    set y {mm}1500           ;# la valeur nue prend le type mm
    set {mm}t 1500
    set y {int}$t            ;# int : la base d'un nominal
    set y {m}$t              ;# erreur : type mismatch ... use type cast m
    set y [type cast m $t]   ;# 1.5 : la conversion s'écrit
    set y {zz}5              ;# erreur : unknown type "zz"
    type {mm}1500            ;# donner un type, sans variable (sans convertir)

Ce qu'une annotation accepte sur une valeur typée : ce qui garde la chaîne (élargissement, base
d'un nominal, prédicat tenu, variante vers sa somme, toute valeur vers `string`, une liste
structurelle vers son nominal). Une règle `type convert`, une famille, une autre variante, une
troncature : `type cast`. `type match T $v` dit d'avance lequel des deux (`auto` ou `cast`).

**Deux types : celui de la variable, celui de la valeur.** `set y {m}1500` laisse `y` libre et
range un `m` ; `set {m}y 1500` donne à `y` un contrat. `type var y` dit le type de la variable,
`type get $y` celui de la valeur.

**`list` garde les notes.** Une liste de valeurs notées est une donnée : `list {(mm)}1500
{(zz)}3` rend deux éléments nus notés `mm` et `zz` (même si `mm` est un type), qu'on filtre :
`lmap e $L {if {[note has $e mm]} {set e} else continue}`. Pour un élément typé :
`list [type {mm}1500]`. Une tête écrite sur un élément (`list {mm}1500`) n'est pas une note :
`list` ne la régit pas, et la commande qui relit l'élément la refuse si elle est ambiguë.

**Une donnée ou un appel (13 décembre ; 17 décembre).** Une liste fait des **données**
(EDIAS : *every data is a string*, relue par l'analyseur de listes) ; un appel se construit par
`call` (ECIAL : *every call is a list*, de mots marqués, dont la chaîne est une commande). `list`,
`lappend`, `linsert`, `lreplace` et `lset` refusent donc une marque d'appel (une signification
enregistrée : `~`, `eq`, `<`, `^`…) :

    list lsearch $L {~}^a
    ;# annotation {~} (regular expression) is not accepted by "list": a list holds data;
    ;# to build a call, use call

sauf sur une cible qui est déjà un appel (une valeur `call`, ou une tête de type : `linsert
{command}$L end {~}^b`). Les types, les étiquettes `{/v}` (qui construisent un élément), les
notes et les options locales restent des données et passent. La raison : une liste qui
gardait une marque ne la gardait pas dans sa chaîne (`eval $l` et `eval "$l "` donnaient deux
résultats différents).

Un appel se construit par **`call`** : `call VERBE ?ARG …?` rend une valeur de type
`command/l` qui garde les têtes de ses mots. Si le verbe existe, sa rection est vérifiée **dès
la construction** : `call concat {zz}5` échoue là où on l'écrit. Une procédure qui relaie ses
marques les passe directement (`lsearch {*}$args`) ou en fait un appel (`call lsearch {*}$args`). `eval`, `uplevel`, `after` l'évaluent sans passer par sa chaîne, qui
garde les têtes (`lsearch {a b} {~}^b`). Un verbe pas encore défini est vérifié à l'évaluation.
Compléter un appel reste possible comme avant : `linsert`, `lappend`, `lreplace` et `lset` sur
une valeur construite par `call` gardent les têtes des mots ajoutés et vérifient la rection du
verbe (`lappend cb {zz}^b` échoue tout de suite) ; le résultat reste un appel `command/l`,
évaluable par `eval` ou `{*}`.

**Une tête de type sur l'argument liste.** `linsert`, `lreplace` lisent une tête sur leur
argument liste, `lappend` et `lset` sur leur nom de variable : la commande travaille dans ce
type et son résultat le garde. `{command}` y désigne la forme liste d'un appel : une liste
ordinaire devient `command/l`, un appel déjà typé garde sa variante si elle est en liste, et
un appel `/s` ou `/e` est refusé (« a list command works on a command in list form »).
`{command/l}` s'écrit aussi. Sur un nom de variable, la tête déclare le type comme
`set {T}nom` : sans contrat, la valeur courante (ou la liste vide) y est lue et le contrat
posé ; avec le même contrat, rien ne change ; la valeur doit entrer dans le type écrit.
Une variable sous contrat `command` garde sa variante `/l` quand on la complète.

    lappend {command}cmd lsearch $L          ;# cmd : command/l
    lappend cmd {~}^a                        ;# la rection de lsearch vérifiée
    set c [linsert {command}$prefixe end $arg]   ;# command/l
    lreplace {command}$c 0 0 lindex          ;# command/l
    lappend {list.int}N 3                    ;# N : list<int>, 3 vérifié

    set c [call lsearch $L {~}^a]      ;# command/l
    eval $c                            ;# l'appel, avec {~}
    call concat {zz}5                  ;# unknown annotation "zz": "concat" accepts none
    set {script}s [call set y 1] [call lsearch $L {~}^a]

**Un paramètre non typé reçoit une option.** Ce qui est écrit sur le mot expire à la liaison : la
procédure le lit comme note (`note get`), étiquettes comprises, et aucun `set` de son corps ne
l'interprète. Un paramètre typé `{T}x` est un constructeur.

**Le relais s'écrit : `annotate`, `annotated`.** `annotate NOTES $v` est la forme calculée de
`{NOTES}$v` : son résultat s'adresse à la commande qui reçoit le mot, et expire avec elle.
`annotated $v` vaut `annotate [note get $v] $v` : la valeur, ses notes remises en attente.

    proc mk {v} { set {forme}S [annotated $v]; type variant $S }
    mk {/cote}2.0            ;# cote
    set tmp [annotate /cote 2.0]   ;# erreur : c'est ce set qui reçoit le mot

**Une chaîne typée est un élément, pas une liste.** Les commandes de liste voient une valeur
typée scalaire (`string`, un nombre, un nominal de chaîne) comme un seul élément, quels que soient
ses espaces ou ses accolades : `llength $s` vaut 1, `lindex $s 0` rend la chaîne entière, tout
autre indice est hors de la liste (vide, comme partout en Tcl), `foreach` fait une seule itération.
La seule porte vers la liste est `split`, qui part de la chaîne et rend une liste nue :

    set s [type cast string "a {b c"]
    llength $s               ;# 1 (sans type : erreur, unmatched open brace in list)
    split $s                 ;# a \{b c : trois morceaux, nus

C'est le conseil répété depuis toujours aux programmeurs Tcl, « ne pas utiliser de commande de
liste sur une chaîne arbitraire, passer par split », dont l'oubli touche aussi tout ce qui
embarque Tcl (Tkinter, produits industriels : « unmatched open brace in list »). Une valeur
typée `string` le garantit au lieu de le demander. Les valeurs nues ne changent pas :
`foreach x "a b c"` et `lindex $argv 0` restent des listes.

Le défaut que cela corrige se voit aussi ailleurs que dans les chaînes. VecTcl (Christian
Gollwitzer), qui déduit le type d'un tableau de sa seule chaîne, doit interdire l'espace dans
l'écriture d'un scalaire : sans cette règle, le complexe `{3.0+4.0i}` et le vecteur de deux
éléments `{3.0 +4.0i}` ne se distingueraient pas, car « due to EIAS, a string containing a
space is indistinguishable from a list consisting of two elements » (page de conception du type
NumArray, <https://auriocus.github.io/VecTcl/design/20.html>). La convention inverse, celle de
`math::complexnumbers` (tcllib), qui écrit un complexe comme une liste de deux nombres, le
confond avec un vecteur de dimension 2. Une valeur typée est un élément : un `complex` peut
s'écrire avec un espace, il reste un seul élément d'une `list.complex`, et la notation n'a
plus à porter le type.

**Les notes : des données, en texte arborescent.** `note set NOTES $v` et `note add NOTES $v`
posent des notes (jamais des types) ; la syntaxe est celle de `exemples/texte_enrichi` : `,`
sépare des sœurs, `.` descend, `(…)` groupe, `=` donne une valeur, `"…"` cite. La dernière
feuille l'emporte sur ce qui est sur son chemin (comme un raccourci CSS remet à zéro ses
propriétés détaillées).

    set v [note set {style.(gras,couleur=rouge),lien.cible="https://tcl.tk"} 5]
    note get $v              ;# lien.cible="https://tcl.tk",style.couleur=rouge,style.gras
    note has $v style        ;# 1 : un chemin
    note get [note add style $v]     ;# lien.cible="https://tcl.tk",style
    note get [note delete $v style]  ;# lien.cible="https://tcl.tk"

**Lire l'arbre (v18i).** `note get $v` rend le texte regroupé (clés triées, `a.b` pour une
branche à un enfant, `a.(b,c)` sinon) ; `note get $v CHEMIN` rend une branche (son sous-arbre) ou
une valeur, et une erreur pour un chemin absent (`note has` pour tester). `note dict $v` rend un
dict imbriqué (une feuille sans valeur y vaut `{}`) ; `note dict -paths $v` le dict plat
`{chemin {valeur}|{}}`, sans ambiguïté. `note merge $parent $v` écrit un héritage : `$v` avec
les notes de `$parent` dessous, les siennes l'emportent. Rien n'est hérité sans être écrit.

    note get $v                    ;# lien.cible="https://tcl.tk",style.(couleur=rouge,gras)
    note get $v style              ;# couleur=rouge,gras
    note get $v style.couleur      ;# rouge
    dict get [note dict $v] style couleur        ;# rouge
    note get [note merge [note set style.italique x] $v]
                                   ;# lien.cible="https://tcl.tk",style.(couleur=rouge,gras,italique)

**Des valeurs calculées entre accolades (v18j).** Comme celui d'`expr`, le texte d'une
annotation est littéral pour le parseur ; c'est la machinerie des annotations qui substitue les
**valeurs de notes** `=$nom`, `=${nom}`, `=[script]`, quand le mot est évalué, dans la portée
de celui qui l'a écrit. Une substitution est une valeur entière, jamais relue : une virgule ou
un guillemet dans `$c` reste dans la valeur. Ailleurs (un type, une clé, un chemin), `$` garde
son sens : `list($n).f64le` désigne toujours un champ.

    set c "bleu,gras"
    list {(style.couleur=$c)}5           ;# une note : style.couleur="bleu,gras"
    list {(lien.cible=[url $page])}$x    ;# le résultat de la commande
    set y {{int}(unite=$u)}5             ;# un type, puis ses notes
    list {(a,b)}5                        ;# écrit dans le source : deux notes, a et b

Une note ne devient jamais un type, même après un `type def` de son nom ; les notes lues dans un
texte (`type parse`) ou portées par un élément sont des données. Les proto-types de
`type debug` se posent donc par `note set` (`exemples/mise_au_point/proto_types.tcl`).

**Un préfixe : la tête, puis les notes entre parenthèses (13 décembre).** Le sens d'une
annotation sur une valeur dépend de celui qui la reçoit : le contrat de la variable, les
paramètres d'une procédure, son type de retour, ou la commande qui régit le mot. Un préfixe
porte une tête, lue par le receveur, et des notes, une forêt écrite entre parenthèses :

| écriture | sens |
|---|---|
| `{/nom}v` | nomme une partie du receveur : un champ, une variante, un paramètre |
| `{X}v` | lu par le receveur : un type, une préposition |
| `{X(p)}v` | une préposition et ses paramètres, lus par la commande (`{<<(enc=utf-8)}`) |
| `{{T}(couleur=rouge)}v` | un type, puis des notes |
| `{(couleur=rouge)}v` | des notes seules (le type vide) |
| `{{X}()}v` | X est un type, explicite (validé, jamais converti) |
| `{@nom}v` | une note d'instrument (`type debug`), abréviation de `{(@nom)}v` |

Les accolades autour du type séparent les deux sens des parenthèses : `{int(u,8)}` est une
famille avec ses paramètres, `{{int}(u=kg)}` un `int` avec des notes. Les paramètres d'une
préposition ne sont pas des notes : ils qualifient la tête le temps de l'appel, les notes
voyagent avec la valeur. Dans les notes, les blancs et les sauts de ligne autour des
`,` `.` `(` `)` `=` sont ignorés, ce qui permet d'écrire sur plusieurs lignes :

    set {commande}c {{commande}(client=Dupont,
             livraison.(ville=Lyon, delai=3))}$donnees

Une note d'instrument est une racine de la forêt marquée par `@`, et peut être un arbre :
`{(@capteur.(trace,step))}$mesure` ; `type debug` passe au crochet chaque feuille
(`@capteur.trace`), et la feuille dit l'instrument (`trace` trace, les autres s'arrêtent) ;
`type debug when capteur …` vaut pour toute la branche.

**Une note ne s'écrit pas comme une tête.** `{zz}5`, quand `zz` n'est pas un type, est une
erreur (« write {(zz)} for a note ») ; `{b=1}5` aussi (« is now written {(b=1)} »). Sans
contrat (`set x …`, un élément de `list`), quand X est un type connu, rien ne dit si c'est un
type ou une note : l'écriture est refusée, `{{X}()}` ou `{(X)}` la précisent. `{list}` sans
paramètre reçoit des éléments typés ou annotés (c'est `list<any>`). Convertir reste
`type cast T $v`.

Retirées, avec un message qui donne la nouvelle écriture : les sections `{T{ }n}`,
`{T{notes}n}`, `{{ }n}`, `{{}n}`, `{X{}}` ; les notes lisibles `{b=1}` ; `{T@notes}`
(écrire `{{T}(notes)}`) ; l'étiquette qualifiée `{P/champ}` (écrire `{/champ}`) et l'ancienne
étiquette `{champ:}`.

**`{list}` et `{dict}`** sont des options des commandes qui consomment une valeur (`foreach`,
`lmap`, `lassign`, `dict for`, `dict map`) : elles lisent un produit comme une liste ou un
dictionnaire. Ailleurs : `type cast list $p`.

## Les significations enregistrées et le préfixe `{|<}` (14 décembre)

**Une même tête, le même sens partout.** Certaines têtes ont un sens global, mais c'est la
commande qui les traite : l'interpréteur enregistre ce qu'elles veulent dire, et une commande
y adhère par sa rection. Une signification choisit, pour l'appel, la lecture du mot (le type
d'objet vers lequel il est converti) ; la chaîne ne change pas, et ce qui reste après l'appel
est un cache (un motif `{~}` reste compilé).

| signe | sens | adhérents |
|---|---|---|
| `{~}` | expression régulière | `lsearch`, `switch`, procédures |
| `{glob}`, `{%}` | motif glob (`%` : le signe court) | `lsearch`, `switch`, procédures ; `exec` (`{%}`, les noms de fichiers) |
| `{eq}` | chaîne exacte | `lsearch`, `switch`, procédures |
| `{==}` | nombre | `lsearch`, `switch`, procédures |
| `{<}` `{<@}` `{<<}` | source : chemin, canal, donnée | `exec`, `puts` |
| `{>}` `{>>}` `{>@}` | destination : fichier écrasé, fichier en ajout, canal | `exec`, `puts` |
| `{^}` | niveau de pile | `uplevel` |

    switch $x {~}^[0-9]+$ {…} {glob}a* {…} {eq}default {…} default {…}
    lsearch $L {glob}a?
    uplevel {^}$n $script        ;# $n est un niveau (« bad level » sinon)
    uplevel {--}$script          ;# $script est le script, jamais un niveau

Dans `switch`, chaque branche choisit sa sorte de motif, quel que soit le mode de la commande
(`{eq}default` est la chaîne « default »). Une tête non admise se nomme : « annotation {~}
(regular expression) is not accepted by "puts" ». Une procédure adhère par
`mark admit NOM {~ glob eq ==}` et compare par `mark match ?-nocase? VARIABLE CHAINE` (selon
la tête du mot rangé, glob sans tête). `mark meaning` liste les signes, `mark meaning SIGNE`
les décrit ; `mark meaning disable SIGNE ?ENFANT?` retire une signification (refusée partout)
de l'interpréteur ou d'un enfant ; un interpréteur sûr ne peut pas changer les siennes : c'est
son maître qui les règle.

**`type`, `note`, `mark`.** Trois commandes, trois durées : `type` pour les types (une lecture
qui dure), `note` pour les notes au long cours (elles voyagent avec la valeur), `mark` pour les
marques d'appel (prépositions, adverbes), jetées après l'appel. Une substitution livre le
contenu, jamais la marque : on lit une marque par le nom de la variable qui a reçu le mot.

    proc trouve {L motif} { … [mark get motif] … }   ;# pas [mark get $motif]
    proc relais {args} { foreach a $args { switch [mark get a] { … } } }

`mark` (sans argument) : l'adverbe de l'appel ; `mark get NOM ?TABLE?` (vérifiée contre TABLE) ;
`mark params NOM` (les paramètres d'une marque qualifiée, un dict) ; `mark match`, `mark meaning`,
`mark admit`. `annot` reste un temps comme ancien nom.

**Une procédure déclare ses marques.** Entre parenthèses, après le type du paramètre (ou seules,
pour un paramètre non typé), les marques que le paramètre régit ; sur le nom de la procédure,
ses adverbes. La rection est posée à la définition : chaque mot est vérifié contre son
paramètre, une marque non déclarée est refusée avant l'appel.

    proc trouve {L {(~,glob,eq,==)}motif} { … [mark match motif $e] … }
    proc {int}compte {{list}L; {{string}(~,eq)}motif} { … }
    proc relais {{(<,<<,<@,>,>>,>@)}args} { foreach a $args { switch [mark get a] { … } } }
    proc {(-vite,-lent)}allure {x} { … [mark] … }      ;# {-vite}allure 1

    trouve {a} {<}f   ;# annotation {<} (file name) is not accepted by argument "motif"
                      ;# of "trouve": must be ~, glob, eq or ==

`mark get NOM` lit la marque même d'un paramètre typé (qui reçoit la valeur convertie). Les
méthodes TclOO, les constructeurs et les lambdas d'`apply` déclarent leurs marques de la même
façon ; elles sont vérifiées à la liaison (« … is not accepted by argument "motif" of the
lambda »), et une méthode ou une lambda sans déclaration les refuse, comme une procédure.
Pour relayer une étiquette, une lambda la déclare : `apply {{{(/cote,/nom)}v} {…}} {/cote}2.0`.
Une signature à options vérifie l'union des marques, pas chaque position. `mark admit` reste
disponible pour une commande définie ailleurs.

**Le `dict` variadique.** `{dict.T}args` prend des paires clé valeur (un nombre impair de mots
est une erreur : « args takes key value pairs ») ; `keys.(…)` et `values.(…)` disent les marques
des clés et des valeurs :

    proc mon-switch {{string}x; {{dict.string}(keys.(~,glob,eq,==), values.(<<))}args} {
        dict for {k v} $args { … [mark get k] … }
    }
    mon-switch $s {~}^a corps1 {eq}b corps2
    ;# {<<}a en clé : annotation {<<} (data) is not accepted by argument "args" (key) of …

**L'arbre des marques.** Une marque peut avoir ses paramètres ; la déclaration les dit sous la
marque, avec un point, et l'appel les écrit entre parenthèses (la forme qualifiée) :

    proc lis {{{string}(<<.(~,eq,%), <)}f} { list [mark get f] [mark params f] $f }
    lis {<<(%)}file*        ;# <<(%) … file*
    lis {<<(glob)}x         ;# annotation {<<(glob)} is not accepted by argument "f" of "lis":
                            ;# {<<} admits ~, eq or %
    lis {<(enc=utf-8)}x     ;# sans sous-arbre déclaré, les paramètres sont libres

**`exec {%}motif`.** Le motif est remplacé par les noms des fichiers, avant la lecture du
pipeline, et la commande est lue en syntaxe stricte (un nom de fichier n'est jamais une
redirection) ; aucun fichier : erreur, comme `glob`.

    exec wc -l {%}*.c               ;# ≡ exec wc -l {*}[glob *.c]
    exec $bat {%%}COMSPEC           ;# Windows : %COMSPEC%, développé par cmd (un .bat seulement)

**`puts` et les sources.** `puts {<}$fichier` écrit le contenu du fichier, `puts {<@}$canal`
ce qui reste à lire du canal (laissé ouvert), `puts {<<}$texte` le texte (comme sans tête).
La copie se fait par blocs : le contenu ne devient jamais une seule valeur Tcl. Le saut de
ligne final suit la règle de `puts` (`{-nonewline}puts {<}$f` pour une copie exacte).
`{<(enc=E)}$f` lit le fichier dans l'encodage E (`binary` : les octets bruts).

    puts $sortie {<}$journal             ;# cat $journal >> sortie

**Chaque mot dit ce qu'il est : l'arité s'ouvre.** Une destination annotée (`{>}$f` écrasé,
`{>>}$f` en ajout, `{>@}$canal`) peut se trouver n'importe où ; tous les autres mots sont des
données, écrites bout à bout, sans séparateur, puis le saut de ligne (règle de `puts`). Sans
destination annotée, la règle habituelle : de deux mots ou plus, un premier mot ordinaire est
le canal. Plusieurs données ne sont permises que si une tête (destination ou source) le dit :
`puts a b c` reste une erreur. `{>(enc=E)}$f` écrit dans l'encodage E ; un fichier ouvert par
`puts` est fermé à la fin de l'appel. Un premier mot pris pour le canal par sa seule place n'est
jamais deviné comme donnée (ni par sa représentation interne, ni par son nom) : s'il n'est
pas un canal, l'erreur dit comment écrire la donnée (`{<<}"bonjour "`) ou la destination
(`{>@}stdout`).

    {-nonewline}puts {>}$dest {<}$f1 {<}$f2     ;# cat f1 f2 > dest
    puts {>>}$journal "[clock seconds] " {<}$entree
    puts {<}$f1 {<}$f2                          ;# vers stdout

**`{|<}$var` : lire la variable et lui retirer sa référence.** Un préfixe du parseur, pas
une tête pour la commande : la variable reçoit la valeur vide (elle existe toujours ; une
trace d'écriture se déclenche), et la valeur arrive à la commande non partagée, qui peut la
modifier sur place au lieu de la copier :

    set L [lreplace {|<}$L 0 0 x]     ;# 1 000 000 d'éléments : 2,4 µs au lieu de 1,8 ms

Il s'écrit seulement devant une substitution de variable (`$nom`, `${nom}`, `$nom(i)`) ;
ailleurs, c'est une erreur d'analyse. C'est le « K » (`$L[set L {}]`), écrit.

## Notes et types ensemble ; le texte canonique (v18k)

**Les notes suivent la valeur, à toute profondeur.** Écrite par un chemin (`set L(0) $n`,
`set P(y) $n`, `set LP(1.x) $n`), placée dans un champ à la construction (`set {pt}P $n 2`), lue
par un chemin (`$P(x)`, `$P(x,y)`, `$P(*)`), une valeur garde ses notes comme dans une liste
(`lset`, `lappend`). Seules les notes-données suivent : une annotation encore en attente
(`{/x}1`, l'étiquette d'un champ) est pour le constructeur. Un élément noté prend
l'écriture canonique des nombres (`1.0`) comme les autres.

**Ce qui sort d'une collection typée garde son type.** Le type d'élément est porté une fois par
la collection et posé à la sortie (pas de copie par élément, la forme compacte reste) :

| sortie de `{list.mm}M` / `{dict.mm}D` | résultat |
|---|---|
| `lindex`, `$M(i)`, `lassign`, `foreach`, `lsearch -inline`, `dict get`, `dict for`, `$D(k)` | un `mm` (ses notes comprises) |
| `lrange`, `lreverse`, `lsort` (`-unique`, `-command` compris), `lsearch -all -inline`, `$M(i:j)` | une `list.mm` |
| `dict values` | une `list.mm` |
| `dict filter` | un `dict.mm` |
| `lmap`, `lappend` sur le résultat, `linsert`… | un calcul : valeur ordinaire |

Une collection nominale (`poly`, de `list.double`), à longueur fixe ou à prédicat garde son type
si la tranche y entre, sinon `list.T`. Le comparateur de `lsort -command` reçoit des valeurs
typées : un paramètre libre les accepte toutes (il vaut `any`), un paramètre `{kg}` refuse un
`mm`. Les scalaires de base (`list.int`, `list.double`) restent nus dans une boucle (v16s) : un
`5` nu et un `int` 5 entrent aux mêmes endroits. Dans `expr`, `x is T` répond comme `type is T $x` : une
variable `{kg}c` n'est pas un `mm`, même si les deux types sont des `int`.

**`type canonic` et `type parse`, leurs modalités.** Les deux commandes prennent les mêmes
options, dans n'importe quel ordre : `-type`, `-notes`, `-value`, `-deep`, `-list`. Sans option :
tout, à toute profondeur.

| `type canonic …` sur `mm` noté `ok`, valeur 5 | rend |
|---|---|
| (rien) | `{{mm}(ok)}5` |
| `-value` | `5` (la chaîne ordinaire) |
| `-type` / `-notes` / `-type -notes` | `mm` / `ok` / `{mm}(ok)` (le préfixe seul) |
| `-type -value` | `{mm}5` (sans `-deep` : les éléments restent nus) |
| `-list` | `mm ok 5` : type, notes (forme de `note get`), valeur |

Dans une structure, un élément écrit en préfixe ce que la structure ne dit pas : ses notes
(`{list.mm}{{{(ok)}5} 7}`), son propre type sous `any` (`{list.any}{{{mm}3} x}`), les notes d'une
variante (`{{/fahrenheit}(q)}2.0`) ; un scalaire qui aurait la forme d'un préfixe s'écrit
`{}texte`. Une liste sans type dont des éléments sont annotés s'écrit `{list}`. Sans `-type`,
une structure s'écrit `{list}` ou `{dict}`, connus de tous. `type parse` relit tout cela
exactement (aller-retour vérifié au hasard, t148) ; ses options disent ce que la valeur relue
garde : `-value` la chaîne ordinaire, `-type` sans les notes, `-notes` sans les types (et un
type inconnu n'est alors pas une erreur). Rien n'est jamais exécuté : `[cmd]` et `$v` d'un
texte relu restent du texte.

`-list` rend les parties dans l'ordre type, notes, valeur, pour `lassign` ou une affectation
par tuple ; `type parse -list` coupe un texte canonique par la syntaxe seule (le type peut être
inconnu du destinataire, qui décide) :

    lassign [type canonic -list $v] t n val      ;# mm ok,src=capteur 5
    expr {(t, n, val) = [type canonic -list $v]}
    note set $n [type cast $t $val]             ;# la valeur refaite
    type parse -list {{{inconnu}(a)}5}          ;# inconnu a 5

La chaîne d'une valeur typée reste sa valeur nue partout (EIAS) ; le texte canonique est le
format déclaré des échanges entre deux mondes typés (interpréteurs, threads, fichiers). Côté C :
`Tcl_GetCanonicObj(interp, v, flags, &res)` et `Tcl_ParseCanonicObj(interp, text, flags,
&res)`, drapeaux `TCL_CANON_VALUE`, `_TYPE`, `_NOTES`, `_DEEP`, `_LIST`, `_ALL`
(tclAnnotatedApi.h).

**Les conversions du noyau ne perdent plus l'annotation.** Une commande qui lit un nombre, un
motif, un script, un nom de commande, une option, une sous-commande, un canal, un encodage, un
espace de noms ou un format d'horloge dans une valeur typée travaille sur son contenu : la
valeur garde son type et ses notes (noyau/annot-conversions.patch). Le détecteur
`::tcl::unsupported::annotlost on|off|get|clear` (ou `TCL_TYPE_TRACE=lost`, sur stderr) relève
chaque perte restante : la commande, le type, les notes, la valeur.

Une valeur typée prise comme nom de variable (`set $vn`, `upvar 0 $lien L`) garde son type : la
recherche de la variable travaille sur une copie de son texte (noyau/nom-annote.patch).

Limite connue, où la chaîne reste juste mais l'annotation part :

* le type d'une extension (Tk, une bibliothèque en C) qui range sa propre représentation dans
  l'objet (`Tcl_ConvertToType`) : l'extension lit ensuite l'objet lui-même, on ne peut pas lui
  faire lire le contenu.

Le contrat de la variable survit (ses écritures restent contrôlées) ; seule la valeur courante
perd son type et ses notes. **Le repli** : garder les valeurs typées et notées côté Tcl, et ne
passer à l'extension qu'une copie nue :

    .b configure -background [type canonic -value $fond]

`type canonic -value` fabrique toujours un objet neuf qui ne porte que la chaîne ; l'original
garde son annotation. Il faut une vraie copie : `string cat $v` d'un seul argument rend le même
objet et ne protège rien. Coût : une copie de chaîne par appel, et l'extension reconvertit la
copie à chaque fois (négligeable pour une option de Tk, à éviter dans une boucle serrée).

## Types binaires : lire et écrire des octets (`type binary`, `chan binary`)

Un champ dit, par son TYPE, comment il s'écrit en octets. Rien d'autre à apprendre :
c'est le principe de `bitarray(16)`, qui porte déjà sa largeur. Le `.` ne sert qu'à
COMPOSER (`list(3).T`) ; la représentation est dans les parenthèses du type.

    type def mz {"MZ"}                           ;# une constante : somme d'un littéral
    type def entete {
        {mz}magic = MZ; {int(u,16,le)}version; {string(raw,4)}reserve;
        {string(utf-8,z)}nom
    }

| type | représentation |
|---|---|
| `int(u,n)` / `int(s,n)` | entier non signé / signé de n bits (multiple de 8, 8 à 1024) |
| `double(32)` `double(64)` | flottant IEEE |
| `string(raw,N)` | N octets bruts |
| `string(ENC,N)` | texte sur N octets, complété par des NUL |
| `string(ENC,z)` | texte terminé par un NUL (2 octets en utf-16, ucs-2) |
| `bitarray(n)` | n bits (multiple de 8), lus comme un entier non signé |
| `"MZ"` (somme de littéraux de même longueur) | une constante, vérifiée par le type |
| `list(N).T`, un produit de ces types | N éléments ; l'imbrication est permise |

`ENC` : `raw ascii latin1 utf-8 utf-16le utf-16be ucs-2le ucs-2be`. Un texte qui ne
s'encode pas sans perte (`é` en ascii) ou qui ne tient pas dans N octets est refusé.

**Boutisme.** Dernier argument : `be` (big-endian, ordre réseau) ou `le` : `int(u,16,be)`,
`double(64,le)`, `bitarray(16,msb0,be)`. Sans lui, c'est celui de l'appel (`-endian`, little
par défaut). Il ne change pas les valeurs : `int(u,16,be)` et `int(u,16,le)` sont
interchangeables.

**Élargissement automatique.** Un raffinement entre là où l'on attend un type plus large :

    set {int(u,8,be)}u 3
    set {int}n $u                    ;# ok : tout int(u,8) est un int
    set {double}x $u                 ;# ok
    set {int(s,16)}s $u              ;# ok : 0..255 tient dans -32768..32767
    set {int(u,8)}v $n               ;# refusé : rétrécissement (cast explicite)
    set {list.int(u,8)}L $liste_int  ;# refusé aussi pour les listes

Un type défini par `type def port int(u,16)` reste nominal : `port` entre dans un int, mais
un simple `int(u,16)` n'entre pas dans un `port`.

**Alignement.** Par défaut les produits sont compacts (packed), comme les en-têtes réseau et
PE/ELF. `-align natural` (ou `-align N`) ajoute le remplissage du C et de LLVM : chaque champ
commence à un multiple de son alignement (sa taille, plafonnée à 8 ou N), la taille d'un
produit est arrondie à son alignement. Remplissage à zéro à l'écriture, ignoré à la lecture
sauf `-strictpad 1`.

    type binary entete                           ;# la représentation, vue du noyau
    type binary decode entete $octets ?-offset N? ?-endian E? ?-consumed VAR? ?-align A?
    type binary encode entete $valeur ?-endian E? ?-align A?
    chan binary read  $canal entete ?-endian E? ?-align A?   ;# le canal avance
    chan binary write $canal entete $valeur ?-endian E? ?-align A?
    type binary {sizeof?}entete ?-align A?

La lecture et l'écriture sont écrites en Tcl (`layout/filebinary.tcl`) au-dessus du noyau : `type binary`
décrit, décode et encode des octets en mémoire, `chan binary` lit et écrit sur un canal. Le nom
`file binary` (l'ancien) reste disponible comme alias.

**`type binary`, interrogations et verbes.** Les questions sur un type s'écrivent par une
annotation locale sur l'argument de type (le `?` final la distingue de tout nom de type) ;
les actions sur des octets restent des verbes :

    type binary entete                          ;# la représentation (forme nue)
    type binary {what?}$T                       ;# idem
    type binary {sizeof?}$T ?-align A?          ;# taille en octets (erreur si variable)
    type binary {is?}$T $octets ?-exact 1?      ;# 1 si $octets est décodable en T, sinon 0
    type binary decode T $octets ...            ;# lit les octets en mémoire
    type binary encode T $valeur ...            ;# idem encode
    type binary deref ...                       ;# idem deref
    type binary space ...                       ;# idem space (référentiels nommés)

`{is?}` accepte par défaut un préfixe valide (reconnaître un en-tête) ; `-exact 1` exige que
les octets soient tous consommés. Une option invalide, un type inconnu ou sans représentation
binaire restent des erreurs : seul l'échec du décodage donne 0. Une annotation inconnue qui se
termine par `?` est une erreur (`unknown question "oups?"`) ; toute autre annotation est
ignorée. Un type qui porte le nom d'un verbe (`type def decode ...`) reste décrit par
`type binary decode`, tant qu'aucun autre argument ne suit. `decode`, `encode`, `deref` et
`space` demandent que `layout/filebinary.tcl` soit chargé (sinon : `the binary layer is not
loaded`).

**Alias courts.** `layout/binaliases.tcl` donne des noms brefs aux représentations usuelles
(convention de Rust et de Zig) : `u8 u16 u32 u64`, `i8 i16 i32 i64`, `f32 f64`, avec les
suffixes `be`/`le` (`u16be`, `i32le`, `f64be`), et `cstring`, `wstringz`, `latin1z`. Ce sont des
`type alias` : la bibliothèque sert aussi de mémo sur les formats binaires.
Les `i8…i64` d'ici sont signés ; les `iN` de LLVM n'ont pas de signe, il n'y a donc pas de
correspondance exacte (les tableaux `[N x T]` et les structures packed correspondent à
`list(N).T` et aux produits).


### Niveau 2 : tailles, nombres, positions et variantes lus dans le fichier

Toujours la même syntaxe : `$champ` dans les arguments du type, comme les paramètres des
types paramétrés, ou un type entier non signé qui sert de préfixe.

| écriture | sens |
|---|---|
| `string(utf-8,int(u,16,be))` | texte précédé de sa taille en octets (chaîne de Pascal) |
| `string(raw,$len)` | N octets, N étant la valeur du champ `len` |
| `string(utf-8,$len - 4)` | une expression Tcl sur les champs déjà lus |
| `list(int(u,8)).T` | liste précédée de son nombre d'éléments |
| `list($n).T` | n éléments, n étant un champ |
| `at($off).T` | la valeur est à la position `$off` du fichier (le curseur ne bouge pas) |
| `corps($tag)` | la somme `corps`, dont la variante est choisie par le champ `tag` |

    type def corps {{pp}1, {pingmsg}2, {string(raw,$len)}3}   ;# noms de variantes = étiquettes
    type def message {{u8}type; {u16be}len; {corps($type)}body}
    type def exe {{mz}magic = MZ; ...; {u32}lfanew; {at($lfanew).pe}nt}

Règles : un `$champ` doit désigner un champ **déjà lu** du produit courant ou d'un produit
englobant (`type binary` le vérifie) ; un champ produit se lit `$h(off)`. À l'écriture, une
taille ou un nombre qui ne correspond pas au champ dont il dépend est une erreur, et
l'étiquette doit être celle de la variante. `type binary {sizeof?}` refuse un type dont la
taille dépend des données. Exemple complet (PE, ELF, messages) : `exemples/niveau2.tcl`.

Exemples : `exemples/layout_plat.tcl`, `exemples/niveau2.tcl`. Limites : pas d'unions ni de
champs de bits partagés, pas de liste « jusqu'à la fin du fichier ».

#### Variante choisie : `S(nom)` et paramètre de type

Une somme `S` peut aussi avoir sa variante **choisie à la définition**, sans champ
sélecteur dans le fichier :

```tcl
type def rep_twoPtr {{ptr}ptr1; {ptr}ptr2}
type def U {{rep_long}l, {rep_twoPtr}tp}

type def Q {{U(tp)}s}               ;# la variante tp, écrite en toutes lettres
type def {R({string}v)} {{u8}k; {U($v)}s}   ;# ou donnée par un paramètre
type binary decode {R(tp)} $octets
```

`U(tp)` est un type d'une seule variante : sa taille est connue (`type binary {sizeof?}`),
la valeur lue est `U(tp)/tp` et il n'y a rien à deviner, même si plusieurs variantes
ont la même forme (ce qui rendait la valeur ambiguë avant). `U($champ)`, lui, garde son
sens : variante choisie par un champ déjà lu. Si `$v` est un paramètre lié du type, c'est
le premier cas qui s'applique. Exemple : `exemples/tcl_obj.tcl` (`Tcl_ObjAs(twoPtrValue)`).
Test : `t36_somme_choisie.tcl`.

#### Le type lien `*(origine,repr).T`

Un champ de fichier contient souvent une adresse, pas la valeur. Le type lien lit l'adresse (`repr`,
un entier) puis la valeur `T` qui s'y trouve ; la valeur du champ est celle de la cible.

    type def pe {{u8}a; {u8}b}
    type def H {{u8}m; {*(//,u32le).pe}r}

Origines, comme dans un système de fichiers : `//` (ou `file://`) début des données, `./` début de la
structure englobante, `../` sa parente, `.` le champ lui-même (voir ci-dessous). Options : `null` (l'adresse 0 signifie
« pas de cible »), `null=V`. Avec `opt(T)` (voir `unit`), une adresse nulle donne `none`, sinon
`some` : c'est la différence entre « nul » et « inexistant ».

Les alias génériques (`type alias {ptr32({type}T)} {*(//,u32le).$T}`) donnent des noms courts :
`ptr32(T)`, `ptr64(T)`, `rel32(T)`, `sub32(T)` dans `layout/binaliases.tcl`. À l'écriture, les cibles
sont ajoutées à la fin, alignées, et les adresses sont calculées. Les types récursifs, `memory://` et les
référentiels nommés sont décrits plus bas. Détails : `noyau/CONCEPTION-lien.md`.

**Le point `.` : l'adresse est relative à l'emplacement du champ.** `./` repère le *début de la
structure* ; `.` repère *le champ lui-même* (l'endroit où l'adresse est écrite). C'est l'origine des
décalages « à partir d'ici », fréquents dans les formats à décalages relatifs (`rel32`) :

    type def H {{u8}m; {u8}pad; {*(.,u8,null).rec}r}   ;# le champ r est à l'offset 2
    type binary decode H "\x01\x00\x01\x07\x08"        ;# 1 0 {7 8} : 2 + 1 = 3

    type def I {{u8}m; {u8}pad; {*(./,u8,null).rec}r}  ;# même résultat, mais avec ./
    type binary decode I "\x01\x00\x03\x07\x08"        ;# 1 0 {7 8} : 0 + 3 = 3

Mémo : `//` début des données · `./` début de la structure · `../` début de la structure parente ·
`.` position du champ. La notation `.` reste volontairement courte ; un nom plus parlant n'est
envisagé qu'après usage.

#### Jusqu'où suivre les liens : `-linkdepth`

Un lien peut être suivi tout de suite ou laissé en l'état. L'option d'appel `-linkdepth` règle le
nombre de liens suivis (comme la portée d'un rayonnement : un rayon gamma traverse tout, un rayon
peu pénétrant s'arrête à la peau) :

    type binary decode H $d                   ;# 1 {7 8}   Inf, le défaut : tout suivre
    type binary decode H $d -linkdepth 1      ;# 1 {7 8}   un niveau de liens
    set h [type binary decode H $d -linkdepth 0]
    puts "$h(m) $h(r)"                        ;# 1 5      aucun lien suivi
    type get $h(r)                            ;# &*(//,int(u,32,le),null=0).rec

Un lien non suivi est un entier annoté (position absolue de la cible dans les données). Copie,
`lindex` et `string cat` gardent l'annotation ; un calcul la perd, et le résultat ne peut plus être
suivi. On suit un lien à la demande, un pas à la fois :

    type binary deref $h(r) $d                ;# 7 8   (-linkdepth 0 par défaut : un seul pas)

Ce qu'on en tire : lire seulement l'en-tête d'un gros fichier ; parcourir une liste chaînée ou un
arbre (le type peut être récursif : `type def N {{u8}x; {*(//,u8,null).opt(N)}next}`) ; localiser un
lien abîmé ; modifier un champ sur place, car `type binary encode` réécrit une adresse non suivie
telle quelle au lieu de réorganiser le fichier. Un cycle n'est une erreur qu'avec `Inf`.


## Référentiels nommés / Named spaces

FR : un lien peut désigner un référentiel enregistré par son nom plutôt que les données de l'appel.

```tcl
set sp [type binary space file $octets -name lib]          ;# valeur annotée de type space
type binary space memory $octets {{4096 4 2}} -name mem    ;# segments {adresse offset taille}
type def H {{u8}m; {*(//lib/,u8,null).rec}r}               ;# file://lib/ est équivalent
type def M {{*(memory://mem/,u32le,null).rec}p}
type binary deref $h0(r)                                    ;# pas de DATA : le référentiel suffit
type binary space list | get NOM | delete NOM
```

Le nom par défaut est calculé (`space1`, …) ; la commande de création enregistre le référentiel ; un nom déjà pris est une erreur. `//nom/` exige un référentiel sans segments, `memory://nom/` un référentiel avec segments ; une adresse hors segments est une erreur. On ne peut pas écrire une vraie cible dans un référentiel nommé : seule l'adresse de frontière (`-linkdepth 0`) se réécrit.

EN: a link can name a registered space instead of the call's data (see the example above). The creation command registers it; the default name is computed; duplicate names are errors; real targets cannot be written into a named space, only frontier addresses.

## Écrire un lien nul / Writing a null link

FR : un champ lien qui a une valeur par défaut et dont la valeur est égale à ce défaut s'écrit comme un lien nul (l'adresse « nulle » du lien, aucune cible n'est écrite). La lecture fait l'inverse : adresse nulle → valeur par défaut. Sans défaut (et sans `opt`), lire un lien nul reste une erreur.

EN: a link field with a default whose value equals that default is written as a null link (the null address, no target written). Reading does the reverse. Without a default (and without `opt`), reading a null link is still an error.

## -dedupe : partager les cibles identiques / sharing identical targets

FR : `type binary encode TYPE VALEUR -dedupe 1` (aussi `write`) n'écrit qu'une fois les cibles de liens dont les octets sont identiques ; les liens concernés reçoivent la même adresse. Par défaut (`-dedupe 0`) chaque cible est écrite. Seules les cibles sans lien imbriqué sont mises en commun (les adresses internes d'une cible dépendent de sa position) ; la relecture donne la même valeur.

EN: `-dedupe 1` writes link targets with identical bytes once and gives the links the same address. Default is off. Only targets holding no nested link are shared; reading back gives the same value.

## Taille dépendante d'un champ : vérifiée à la construction / size depending on a field: checked at construction

FR : une liste dont le nombre d'éléments est une expression sur d'autres champs (`{list($n).Sample}items`,
`list($n - 1).u8`) est contrôlée dès la construction du produit : `set {Batch}b(n,items) 3 {{1 1.0 0}}`
est refusé (`field "items" of Batch holds 1 elements, but its size says 3 ($n)`). Les champs omis
comptent avec leur valeur par défaut. Le contrôle ne couvre pas les affectations champ par champ
(`set b(n) 3` : un état intermédiaire est légitime) ; `type binary encode` revérifie à l'écriture.
Les tailles de chaîne en octets (`string(raw,$len)`) ne sont pas contrôlées à la construction.

EN: a list whose element count is an expression over other fields is checked as soon as the product
is built; omitted fields count with their default. Field-by-field assignments are not checked
(an intermediate state is legitimate); `type binary encode` checks again when writing. Byte sizes of
strings (`string(raw,$len)`) are not checked at construction.

## Opérations spécialisées / Specialised operations

Un type est connu dès sa définition : les opérations fréquentes n'ont pas à
le retrouver dans chaque valeur. Chaque type peut porter une table
d'opérations spécialisées, choisie dans un registre : intégrée (listes de
nombres, listes de produits) ou fournie par une bibliothèque chargée.

    type ops list.double        ;# list-scalar
    type ops pts                ;# list-product
    load ./libproduits.so Produits
    type ops list.pt            ;# produits-ordinaires (priorité 10)

Une spécialisation ne fait qu'aller plus vite : même valeur, même texte, même
type. `TCL_TYPE_OPS=off` les coupe toutes ; `TCL_TYPE_OPS=check` exécute
aussi le chemin général et compare (un écart est écrit sur stderr). Le
bytecode s'en sert pour `$P($i.champ)` (le champ lu sans former l'index), et
`{double}x`, `{int}x` reçoivent un résultat d'`expr` dans leur propre valeur
quand la variable est seule à la tenir. Exemple de bibliothèque :
`exemples/ops/` (`tclTypesOps.h`, `make`, `test_ops.tcl`).

## type map : une expression appliquée à chaque élément

    set d [type map {x y z} $P(*.(a,b,c)) {($x + $y * $z)}]
    set s [type map {x} $L {k} $poids {($x * $k)}]

Les listes avancent ensemble (même longueur) ; une liste de K variables
prend une liste de K colonnes, ce que rend un chemin à plusieurs champs. Le
corps est une expression entre parenthèses (la forme de la TIP 759). Faite
de nombres, de variables, d'arithmétique, de comparaisons, de `&&`, `||`,
`!`, `?:` et des fonctions mathématiques usuelles, elle est vectorisée :
traduite une fois en un petit programme, puis évaluée en C, sans objets ; sinon (ou pour un élément qui
déborderait, diviserait par zéro...) par `expr` : le résultat est toujours
celui d'`expr`. L'expression est lue par l'analyseur d'`expr` lui-même (son arbre
canonique, celui de `::tcl::expr::parse`) : mêmes priorités, mêmes écritures (`$x`, `${x}`,
le raccourci `[( E )]`) ; un refus cite la partie hors du sous-ensemble sous forme canonique
(`type map -report`). Comme `lmap`, les variables gardent le dernier élément. Avec `-sum`,
la somme des résultats (comme `::tcl::mathop::+`) ; avec `-min`, `-max`, le plus
petit, le plus grand (comme `::tcl::mathfunc::min`, `max`). Le
résultat est une `list.double` ou une `list.int` en cases quand tous les
résultats en sont. Quand l'expression ne calcule qu'en flottants, elle est
évaluée par blocs de 256 éléments : les valeurs de chaque colonne sont
d'abord rassemblées dans un petit tableau (cases, vues ou objets), puis
chaque opération est appliquée au bloc entier ; un élément qui n'est pas un
flottant simple, ou dont un calcul n'est pas fini, est repris seul par le
chemin ordinaire (le résultat reste celui d'`expr`). `TCL_TYPE_NOBLOCK=1`
désactive les blocs, pour comparer. De 10 000 à 100 000 éléments : 3 à 5 ns
par élément en cases, 9 à 10 ns en objets, contre 100 à 150 ns avec `lmap` ;
un million : 7 à 8 ns en cases, 17 à 20 en objets.

**Cumul.** `-fold {s init}` : `s` part de `init`, et le corps donne sa
nouvelle valeur à chaque élément ; la commande rend la dernière (et la
laisse dans `s`), comme

    set s init; foreach u $U v $V { set s [expr {corps}] }

mais sans repasser par l'interpréteur :

    type map -fold {s 0.0} {u} $U {v} $V {($s + $u*$v)}     ;# produit scalaire
    type map -fold {s 0.0} {u} $U {(0.9*$s + 0.1*$u)}       ;# lissage

Le résultat est celui de la boucle, au bit près : les opérations se font
dans le même ordre (pas de sommes partielles parallèles). Quand le sommet du
corps est une opération binaire dont un côté ne lit que `s` (et des valeurs
fixes) et l'autre pas `s`, cet autre côté est calculé par blocs, et seule la
combinaison reste élément par élément, en boucle serrée pour `s ⊕ e` et
`c*s ⊕ e` (⊕ : `+ - *`). Sinon (un `?:`, une fonction de `s` mêlée aux
éléments), le corps est évalué élément par élément en C, ou par `expr`.
Un million d'éléments : produit scalaire et lissage 2,5 à 3 ns par élément
en cases, 8 à 13 en objets, contre 80 ns pour la boucle ; un `?:` 25 ns.

**Sur place : `-in`.** `type map -in VAR(CHEMIN) varList ?varList liste ...?
corps` calcule comme `type map`, la première `varList` liée à ce que
désigne le chemin dans la variable, et écrit le résultat au même endroit :
une valeur par colonne du chemin (un tuple pour une fenêtre). La commande
rend la nouvelle valeur de la variable, comme `lset` ou `ledit`.

    type map -in pl((0,1)::2) {x y} {($x + $tx, $y + $ty)}      ;# translation
    type map -in pl((0,1)::2) {x y} {($c*$x - $s*$y, $s*$x + $c*$y)}
    type map -in L {x} {($x * 2)}                                  ;# toute la liste
    type map -in L(1::2) {y} {k} $coef {($y * $k)}                 ;# avec une autre liste

* Le type de la sortie est celui de la cible : chaque valeur est rangée
  comme par une affectation (validation, cases, prédicats). Une annotation
  du corps (`{T}{(…)}`) n'est qu'une déclaration, vérifiée une fois : `T`
  doit entrer dans le type des éléments de la cible.
* Une signature d'entrée reste permise (pour la cible, son type doit y
  entrer ; pour les listes ajoutées, elle vérifie comme dans `type map`).
* Tout ou rien : les colonnes sont calculées, puis écrites d'un coup.
* Avec un chemin, la variable doit être typée (comme pour `$v(chemin)`) ;
  sans chemin, toute variable.
* Une liste en cases partagée (un paramètre) est copiée une fois, ou pas du
  tout quand le chemin couvre chaque case (`(0,1)::2` sur une liste paire) ;
  les résultats sont écrits à leur pas dans les cases.

**Évalué, compilé, vectorisé.** Une boucle s'exécute de trois façons. *Évaluée* : la
commande est appelée par son nom et fait son travail en C, sans bytecode en ligne (un corps
non littéral, une commande sans procédure de compilation). *Compilée* : traduite en bytecode,
au sens habituel de Tcl ; chaque tour exécute le bytecode du corps et passe par les variables.
*Vectorisée* : la boucle entière est prise comme une seule opération sur la liste, en C, sur
des nombres bruts, sans écrire de variable Tcl pendant la boucle. « Compilé » ne désigne ici
que le bytecode.

La vectorisation est de deux sortes, que le latin nomme : *simplex*, d'un seul pli, et
*complexus*, plié ensemble. Une boucle est un pli (le *fold* de la programmation
fonctionnelle) : les variables écrites forment un état, que chaque élément transforme.
**Simple** : les éléments sont indépendants (un *map*), ou l'état ne fait que combiner
chaque élément par une seule opération (`s ⊕ e` : somme, min, max, comptes) ; ce qui dépend
des éléments se calcule d'un seul tenant, par blocs, et seule la combinaison reste en boucle
serrée, dans l'ordre (le résultat reste celui de la boucle, au bit près). C'est `type map`,
`-sum`, `-min`, `-max`, les cumuls `s = $s + E`. **Complexe** : l'état d'un tour dépend du précédent sans
regroupement possible ; le pli se fait pli par pli, élément par élément, dans l'ordre. C'est
la boucle au corps pur de la v18l (`if` qui écrit deux variables, `max` avec une somme…).
Quand la vectorisation échoue, la boucle se *replie* sur la boucle ordinaire, depuis le
début.

**foreach et lmap vectorisés.** `foreach` et `lmap` demandent, à chaque
appel, à un registre de boucles vectorisables si une entrée sait faire cet
appel-là à l'identique ; sinon, la boucle ordinaire. L'entrée intégrée
s'appuie sur `type map` et n'accepte que :

    lmap u $U v $V {($u*2 + $v)}              ;# ou {expr {$u*2 + $v}}
    foreach u $U v $V {(s = $s + $u*$v)}      ;# ou {set s [expr {...}]} : -fold
    foreach v $L {incr c $v}                  ;# ou {incr c}, {incr c 5}, {incr c [expr {...}]}

avec une variable par liste (ni tracée, ni typée, ni tableau), des listes de
même longueur (au moins 16 éléments), un corps fait d'une expression pure
(le sous-ensemble vectorisable de `type map`), `expr` et `set` intégrés, et, pour
le cumul, `s` existante. Le résultat, les erreurs (message et `errorInfo` :
en cas d'erreur, la boucle ordinaire est refaite depuis le début, le corps
étant pur) et les variables après la boucle sont ceux de la boucle
ordinaire. `(s = E)` garde un opérande tel quel quand `E` en rend un (`$u`,
`?:`, `min`, `max`...), sans le normaliser comme `expr` : ces corps-là
restent à la boucle ordinaire. `incr s ?E?` est un cumul d'entiers : `s`
entière au départ, `E` un entier écrit, `$v` ou `[expr {…}]` ; si une
valeur n'est pas entière, la boucle ordinaire refaite donne l'erreur
d'`incr`. `TCL_TYPE_NOVECLOOP=1` désactive le registre.

Le registre sert aussi aux boucles compilées en ligne, en bytecode (corps littéral dans
une procédure) : quand le corps a l'une de ces formes, la compilation place
devant la boucle un appel à `::tcl::unsupported::vecloop`, qui rend
`{1 résultat}` ou `{0 L1 L2 …}` (les listes, déjà évaluées, pour la boucle
ordinaire, qui suit). Les autres boucles ne changent pas. Un million
d'éléments : `foreach v $s {incr c $v}` 34 → 2,5 ms (octets en cases),
`foreach v $s {(c=$c+$v)}` 44 → 2,4 ms, `lmap v $s {($v*2)}` 73 → 19 ms,
produit scalaire `set d [expr {$d + $u*$v}]` sur deux listes ordinaires
84 → 10 ms ; une boucle courte (moins de 16 éléments) ne coûte rien de
mesurable de plus.

**Ce qu'`expr` sait de lui-même (v18l).** `::tcl::unsupported::exprprofile EXPR` rend le profil
qu'`expr` tire de sa propre analyse : `pure` (le sous-ensemble vectorisable, en nombres bruts) ou
`why`, la raison du refus ; les variables lues (`reads`) et écrites (`writes`) ; parmi les
écrites, `carried` (lues avant d'être écrites, ou écrites sous condition : leur valeur passe
d'une évaluation à la suivante), `temps`, `folds` (`s = $s + E`, `s` lu nulle part ailleurs :
sommable par colonnes) et `conditional` (sous `?:`, `&&`, `||`).

    ::tcl::unsupported::exprprofile {d = $x - 1; s = $s + $d*$d}
    ;# pure 1 … reads x writes {d s} carried s temps d folds s …

C'est la première étape d'un plan : faire décider la vectorisation des boucles par ce profil plutôt
que par la lecture du texte du corps.

`::tcl::unsupported::scriptprofile SCRIPT` fait de même pour un corps de boucle : chaque
commande qui a un profil (`set`, `incr`, `expr`, `(E)`, `if`, `lappend`) est traduite en son
expression équivalente, et le tout est analysé comme une expression. Toute autre commande, ou une
commande redéfinie, rend le corps impur ; `command` la nomme.

    ::tcl::unsupported::scriptprofile {if {$x > 0} {incr p} else {incr n}}
    ;# pure 1 … conditional {p n} expr {($x > 0) ? (p = $p + 1) : (n = $n + 1)} integers {p n}

Un `foreach` dont le corps est pur est vectorisé, de façon complexe (v18l) : plusieurs accumulateurs,
temporaires, `incr`, chaînes `if/elseif/else`, `expr {a = …; b = …}`. Rien n'est écrit avant la
fin ; chaque variable reçoit alors sa dernière valeur par son contrat. Au moindre écart (un
élément qui n'est pas un nombre, une division par zéro, un `incr` d'un double, une écriture
refusée), la boucle ordinaire reprend depuis le début et donne le résultat ou l'erreur à sa
place. `mapreport` le dit : `pass script`, `vectorized complex`. Gain mesuré : ×2 à ×4 sur 2·10⁵ éléments.
`TCL_TYPE_NOSCRIPTLOOP=1` l'éteint.

**Les types récursifs : les sauts `<…>` (v18m).** Dans un arbre, un chemin ordinaire répète
l'arête à chaque niveau : `$T(fils.1.fils.0.v)`. Un saut `<…>` la suit pour vous : `$T(<1><0>v)`.
Chaque saut va d'un nœud à un nœud du même type, par une **arête récursive**. Une arête est un
chemin du type vers lui-même. Les arêtes sont tirées du type, une fois, à sa déclaration :
`typeprofile` les montre (`edges`).

    type def arbre {{double}v; {list.arbre}fils}                 ;# edges fils.*
    type def bin   {"nil" | {{double}v; {bin}g; {bin}d}noeud}     ;# edges noeud.g noeud.d
    type def liste {"fin" | {{double}v; {liste}suite}m}          ;# edges m.suite
    type def rose  {{int}v; {dict.rose}enfants}                  ;# edges enfants.*

Le contenu d'un saut se lit le long de l'arête :
* un **nom** désigne un champ ou une variante de l'arête ; il est facultatif tant qu'une seule
  arête convient ;
* chaque **collection** de l'arête prend le pas suivant du contenu : un indice, une tranche,
  un tuple, une clé de dict, une substitution.

| écriture | équivaut à | |
|---|---|---|
| `$T(<1><0>v)` | `$T(fils.1.fils.0.v)` | une seule arête, par une collection |
| `$T(<fils.1><1>v)` | `$T(fils.1.fils.1.v)` | l'arête nommée, puis son indice |
| `$B(<g><d>v)` | `$B(noeud.g.noeud.d.v)` | plusieurs arêtes : on nomme la sienne |
| `$L(<><>v)` | `$L(m.suite.m.suite.v)` | `<>` : la seule arête sans collection |
| `$R(<b><c>v)` | `$R(enfants.b.enfants.c.v)` | une clé de dict |
| `$T(<(0,2)>v)`, `$T(<0:1>v)` | deux colonnes, une tranche | comme dans un pas ordinaire |
| `$T(<$i><0>v)` | | une substitution, comme ailleurs |

Après le dernier `>`, le reste est un chemin ordinaire dans le nœud atteint, avec ou sans point
(`<1>v` ou `<1>.v`). Un saut peut suivre des pas ordinaires : sur une `foret`
(`list.arbre`), `$F(1<0>v)` saute depuis l'arbre `1`.

Deux sauts parcourent l'arbre et rendent une colonne :
* `<*>` : les enfants, toutes arêtes confondues, dans l'ordre des arêtes. `$T(<*>v)` donne les
  valeurs des enfants ;
* `<**>` : le nœud puis tous ses descendants, en préordre. `$T(<**>v)` donne toutes les valeurs
  de l'arbre, prêtes pour `type map -sum`.

Une arête absente (une autre variante) ne donne pas d'enfant, et un enfant dont la variante n'a pas
de charge (`nil`, `fin`) est sauté. L'écriture suit les sauts (`set T(<1><0>v) 40.0`).
`<*>` et `<**>` ne s'écrivent pas.

Les erreurs nomment les arêtes du type :
* `$B(<>v)` : « <> is ambiguous; name the edge, as <g>: bin has 2 recursive edges
  (noeud.g, noeud.d) » ;
* `$T(<g>v)` : « the hop names no edge… » ;
* `$F(<0>v)` sur la forêt elle-même : elle n'a pas d'arête vers elle-même.

`pathprofile` résout les sauts avec le type donné : le profil est celui du chemin ordinaire
équivalent (`<1><0>v` sur `arbre` : `fils.1.fils.0.v`). `<*>` et `<**>` y sont des pas
`children` et `descendants`, lus élément par élément.

`<` et `>` sont des délimiteurs dans un chemin. Un nom de champ qui en contient ne s'écrit plus
nu. Une substitution reste opaque : un `<` dans `[( $i < $n )]` ne gêne pas.

**Les prédicats dans un chemin (13 décembre).** Après `<**>` ou `<*>`, un prédicat `((…))` ne
garde que les nœuds pour lesquels l'expression est vraie ; le chemin continue après lui. Dans le
prédicat, `.m` est le membre `m` du nœud examiné (`.m.n` un chemin de membres) et `$` seul le
nœud entier, remplacés par leur valeur avant l'évaluation, comme `$` dans un prédicat de type.
Un membre absent (le nœud est d'une autre variante) : le nœud n'est pas retenu, sans erreur. La
syntaxe du prédicat est vérifiée à la lecture du chemin, avant tout nœud : un prédicat mal
écrit est une erreur (« path predicate ((…)): missing operand ») même si aucun nœud n'a ses
membres.

    $E(<**>((.op eq "=" && .left eq "a")).right)       ;# le membre droit de a = …
    set {E(<**>((.name eq "a")))} {expr}{$q - 1}        ;# chaque $a remplacé

On écrit **à travers** un prédicat : chaque nœud retenu reçoit la valeur (au chemin qui suit le
prédicat, ou lui-même), du dernier au premier en préordre. `lappend`, `append` passent par là
aussi. Pour un nom de variable écrit avec des blancs (`set`, `lappend`), entre accolades :
`set {E(<**>((.op eq "=")).right)} 0`. Le texte du prédicat est substitué par Tcl comme le reste
du chemin : `"$v"` y donne la valeur de `v` ; écrire une valeur entre guillemets.

**Le type réservé `expr` (13 décembre).** Une expression rangée en arbre que les chemins, les
sauts et les prédicats parcourent. `set {expr}E {a = 4; b = 5; $a*$b}` lit le texte (par
l'analyseur d'`expr`) ; la chaîne de la valeur est le texte écrit (`a = 4; b = 5; $a*$b`),
et `expr $E` l'évalue. Un arbre construit ou modifié a un texte recomposé, avec les seules
parenthèses nécessaires (`$a * $b`). Chaque nœud est une
variante dont le premier membre, `kind`, dit la sorte :

| variante | écrit | membres |
|---|---|---|
| `n` | `G op D` | `left`, `op`, `right` |
| `pre` | `-$x`, `!$b` | `op`, `right` |
| `call` | `max($a, 2)` | `fn`, `args` (liste d'expressions) |
| `tuple` | `(a, b)` | `items` (liste d'expressions) |
| `seq` | `a = 4; b = 5` | `items` (les instructions) |
| `var` | `$a`, `$T(x)` | `name` |
| `word` | `a` (la cible d'une affectation) | `text` |
| `lit` | `4`, `{x y}`, `"a\nb"` | `text` (la valeur) |
| `str` | `"x$a"` | `text` (substitutions gardées) |
| `cmd` | `[llength $L]` | `script` (des mots source, type `words`) |
| `sub` | `[( … )]` | `expr` (une expression imbriquée) |

La définition (`type def expr`) : chaque variante est un produit dont le premier membre est
une constante, `{{"n"}kind; {expr}left; {string}op; {expr}right}n | {{"pre"}kind; …}pre | …`.
**Les mots source : le type `words`, la variante `command/words` (13 décembre).** Une liste
dont chaque élément est le texte source d'un mot (`$L`, `"x $y"`, `{a b}`, `[f $x]`, `{~}^b`) :
les substitutions se font à l'évaluation, dans le cadre qui évalue. `set {command}c
{/words}{puts "x vaut $x"}` lit le texte en mots (une seule commande) ; la chaîne de la valeur
est la commande, `eval $c` l'évalue. À côté de `call`, qui range les valeurs tout de suite
(`/l`), `/words` garde le source : un rappel structuré.

Les commandes de liste y ajoutent un mot par argument. Un argument est un **mot-valeur**,
protégé pour redonner cette valeur (`lappend c {a b}` ajoute `{a b}`, `lappend c {$x}` la
chaîne `$x`) ; `{words}X` ajoute le **source** `X` (`lappend c {words}{$x}` : la valeur de `x`
à l'évaluation). Un mot qui porte une tête la garde (`{~}^b`). Le membre `script` d'un nœud
`cmd` d'une expression est de type `words` :

    set {expr}E {[list $x] eq "5 5"}
    lappend {E(<**>((.kind eq "cmd")).script)} {words}{$x}
    set E                     ;# [list $x $x] eq {5 5}

Plusieurs commandes entre crochets (`[a; b]`) restent une chaîne à substitution (`str`).

La chaîne d'un appel, d'un script ou d'une expression est ce qu'affiche `puts`, têtes des mots
comprises : `string range`, `string length`, `string first` la lisent, pas le contenu.

Un appel `/s` (une commande en texte) se lit en mots par les commandes de liste : `llength`,
`lindex`, `foreach` y voient ses mots source (`lindex $s 1` vaut `"x vaut $x"`, guillemets
compris), et `lappend`, `linsert`, `lreplace`, `lset` le complètent en `command/words`, avec la
même règle des mots-valeurs. Un `/s` de plusieurs commandes est refusé (« holds more than one
command »), un `/e` aussi (sa forme structurée est l'arbre : `$c(e.left)`).

Une commande `/e` (le type `command`, le script structuré) est une valeur de ce type :
`set {command}c {/e}{$a * 2}` range l'arbre, `eval $c` évalue son texte source, et
`$c(e.left.name)` vaut `a`.

Une valeur `expr` évaluée comme un script est l'expression (la commande `(…)`) :
`set {expr}e {$x * 2}; eval $e` vaut 10 si `x` vaut 5, et `uplevel 1 $e` l'évalue chez
l'appelant, son bytecode gardé.

**Structures de contrôle maison.** Un paramètre `{script}` reçoit un texte et le lit en
script, commande par commande (chaque commande un `command/words`, commentaires sautés) ;
`uplevel 1 $corps` l'évalue par son texte, compilé une fois. Un paramètre `{expr}` se passe
de `[list expr $c]` :

    proc repeter {{int}n; {script}corps} {
        for {set i 0} {$i < $n} {incr i} { uplevel 1 $corps }
    }
    proc tantque {{expr}c; {script}corps} {
        while {[uplevel 1 $c]} { uplevel 1 $corps }
    }
    set k 0; tantque {$k < 3} { incr k }      ;# k vaut 3

Les codes de retour (`break`, `return`, les erreurs) sont ceux d'un `uplevel` ordinaire.
Le corps est évalué par le texte même que l'appelant a écrit : sa chaîne (`puts $corps`)
le montre commentaires compris, `errorInfo` donne ses lignes, `info frame` le fichier et la
ligne de l'appel, son bytecode est gardé d'un appel à l'autre, et un `yield` y passe.

Un nœud se construit aussi par ses champs, sans écrire la sorte :
`set {expr/n}x {/left}{$a} {/op}+ {/right}1` vaut `$a + 1`.

Les arêtes sont `n.left`, `n.right`, `pre.right`, `call.args.*`, `tuple.items.*`,
`seq.items.*`, `sub.expr` : `<left>`, `<right>` (celle de la variante courante, `n` ou `pre`),
`<items.2>` (`tuple` ou `seq`), `<**>` en préordre, l'ordre de lecture d'`expr`. Les chaînes de
`,` et de `;` de l'arbre canonique (binaires) y sont à plat : `$E(items.0)` est la première
instruction. Écrire un texte dans un nœud le lit comme une expression (`set E(items.0.right)
{100*$y}`), avec ou sans `{expr}`. `::tcl::expr::tree TEXTE` rend l'arbre, `::tcl::expr::source
ARBRE` le texte.

    set {expr}E {a = 4; b = 5; $a*$b + max($a, 2)}
    set {E(<**>((.op eq "=" && .left eq "a")).right)} {100*$y}
    lappend {E(<**>((.fn eq "max")).args)} {$z}
    set E          ;# a = 100 * $y; b = 5; $a * $b + max($a, 2, $z)

**Des champs dans un corps de boucle (v18m).** Un corps peut lire les champs de sa variable de
boucle, `$a(x)`, et les défaire par `lassign $a xa ya`, sans perdre la vectorisation complexe.
`scriptprofile` remplace chaque lecture `$a(chemin)` par une variable réservée (`$vecP0`,
`$vecP1`…), et `paths` dit d'où elle vient :

    ::tcl::unsupported::scriptprofile {lassign $a xa ya; set s [expr {$s + $xa*$ya}]}
    ;# pure 1 … expr {xa = $vecP0; ya = $vecP1; s = ($s + $xa*$ya)}
    ;#        paths {vecP0 {a 0} vecP1 {a 1}}

La boucle lit chaque colonne une fois, en nombres bruts :
* sur des cases, à son pas, sans objet ;
* sur des objets, le champ de chaque élément par son rang, en un seul passage.

La variable de boucle n'est pas découpée en éléments quand le corps ne la lit que par ses champs.
Elle reçoit à la fin son dernier élément, typé comme la boucle ordinaire le donnerait. Une liste
non typée, un index substitué (`$a($k)`), un champ qui n'est pas un nombre : la boucle ordinaire
reprend.

| corps, 10 000 points | objets | cases | ordinaire |
|---|---|---|---|
| `expr {s = $s + $a(x)*$a(y)}` | 0,53 ms | 0,45 ms | 1,7 ms |
| `lassign $a xa ya; set s [expr {$s + $xa*$ya}]` | 0,88 ms | 0,54 ms | 1,9 ms |
| `expr {x0 = min($x0, $a(x)); x1 = max($x1, $a(x))}` | 0,64 ms | 0,47 ms | 2,3 ms |
| `if {$a(x) > 0 && $a(y) > 0} {incr c}` | 0,70 ms | 0,39 ms | 1,2 ms |

`vecP` suivi d'un chiffre est réservé dans un corps, comme `vecIncr`.

**Des indices affines (v18m).** Un corps peut aussi lire une liste par un indice qui dépend de
la variable de boucle, à condition que l'indice soit affine : `a·i + b`, une droite, avec
éventuellement un modulo final. `a` est un entier écrit ; `b` et le modulo peuvent venir de
variables que le corps n'écrit pas (`$n`, `$k`), lues à l'appel. Les formes reconnues :
* `[lindex $P IDX]` dans une expression ou `set v [lindex $P IDX]` ;
* `[lindex $P IDX K]`, avec un sous-indice `K` écrit ;
* `lassign [lindex $P IDX] xa ya`.

`IDX` s'écrit comme `lindex` l'accepte : `$i`, `$i+1`, `$i-1`, `[expr {2*$i + 1}]`,
`[(($i+1) % $n)]`, `[expr {$n - 1 - $i}]`. Les indices se calculent en C ; un `lseq` se lit
par son début et son pas, sans un objet par élément. Les valeurs se lisent une fois, en nombres
bruts : dans les cases, dans des objets typés ou dans une liste non typée (des listes de listes,
le style de `geo_brut.tcl`). La boucle ordinaire reprend quand un indice sort de la liste
(`lindex` rendrait `{}`), quand la liste de boucle n'est pas faite d'entiers, ou quand `P` ou une
variable de l'indice est écrit dans le corps. Un indice qui n'est pas affine (`$i*$i`, un indice
lu dans une liste) laisse le corps impur.

    foreach i [lseq $n] {
        lassign [lindex $p $i] xa ya
        lassign [lindex $p [expr {($i+1) % $n}]] xb yb
        set s [expr {$s + $xa*$yb - $xb*$ya}]
    }

| 10 000 sommets | vectorisé | ordinaire |
|---|---|---|
| aire, liste non typée | 1,8 ms | 3,7 ms |
| aire, `poly` en objets | 1,7 ms | 10,9 ms |
| aire, `polyc` en cases | 1,0 ms | 22,5 ms |
| point dedans, cases | 1,0 ms | 20,5 ms |
| lissage `([lindex $L $i-1] + 2*[lindex $L $i] + [lindex $L $i+1]) / 4.0` | 0,64 ms | 11,8 ms |
| paires `[lindex $L [expr {2*$i}]] * [lindex $L [expr {2*$i+1}]]` | 0,17 ms | 2,7 ms |

La boucle ordinaire sur des cases est lente parce que chaque `lindex` refabrique un point ; la
boucle vectorisée lit les cases directement.

**À partir de quand c'est rentable (v18m).** Une boucle vectorisée paie un coût fixe : trouver
le corps analysé, lire les colonnes, écrire les variables à la fin. Ce coût est petit : le corps
analysé est retrouvé par l'adresse de son objet (vérifiée par le texte), sans refaire de clé, et
le refus de `type map` est gardé avec lui. Les variables sont lues sans passer par le chemin
d'erreur, et les interrupteurs `TCL_TYPE_NO…` ne sont relus que quand l'environnement change.
La voie simple (`type map` : une expression, un cumul `set s [expr {$s + …}]`, un `lmap`) garde
aussi son programme : le texte de l'expression est lu et compilé une fois par interprète, puis
repris tel quel (les valeurs fixes, elles, sont relues à chaque appel) ; les copies des listes
de noms de variables sont gardées avec le corps, et les petits tableaux d'un appel sont pris sur
la pile. Sur un produit scalaire de 16 éléments, la boucle vectorisée coûtait presque deux fois
la boucle ordinaire avant ces changements ; elle en coûte maintenant un peu plus de la moitié.
Le seuil dépend de ce que coûte la boucle ordinaire :

| forme du corps | vectorisé à partir de | gain à 16 | gain à 100 |
|---|---|---|---|
| lecture par indice d'une liste typée (`lindex $P $i`, objets ou cases) | 4 éléments | ×4 à ×6 | ×7 à ×16 |
| voie simple : une expression, un cumul, un `lmap` | 8 | ×1,8 à ×2,5 | ×7 à ×9 |
| lecture par indice d'une liste non typée | 10 | ×1,5 | ×2,7 |
| champs de la variable de boucle (`$a(x)`), objets | 10 | ×1,5 | ×2,9 |
| champs de la variable de boucle, cases ; voie complexe sans chemin | 16 | ×1,1 à ×1,4 | ×1,3 à ×3 |

(Voie simple : instructions comptées par callgrind, `dot` et `lmap {expr {$x*2.0 + 1}}`.) Une
boucle de 4 à 7 éléments dont le corps a une forme vectorisable paie le refus, environ 800
instructions (0,1 µs). Jusqu'à cette version, la commande compilée ne tentait rien en dessous de
16 éléments : les seuils de 4 et 10 n'étaient atteints qu'en dehors d'une procédure. Elle coupe
maintenant au plus petit seuil, et chaque voie applique le sien.

**La voie complexe sans arbre (v18m).** La voie complexe ne parcourt plus l'arbre de
l'expression à chaque élément. Le corps est traduit une fois, et le meilleur de trois programmes
sert à l'appel :

* **par blocs** (`program blocks`) : le corps ne calcule qu'en flottants et toutes ses entrées
  sont des doubles (colonnes en cases, éléments, valeurs fixes et de départ) ; ses sous-calculs
  qui ne lisent aucune variable écrite par le corps (`$a(x)*$a(y)`,
  `sqrt($a(x)*$a(x) + $a(y)*$a(y))`) se font par blocs de 256 éléments, comme `type map`, et le
  reste passe d'un élément au suivant ; un reste de la forme `s = s + T` (ou `-`, `*`) se fait
  d'un trait ;
* **flottant** (`program float`) : même condition, sans sous-calcul à sortir (`s = $s + $a`) ;
  le corps sur des doubles, élément par élément ;
* **linéaire** (`program linear`) : le cas général (entiers, `if`, `incr`, comparaisons) ; une
  suite d'opérations sur une pile de nombres, avec des sauts pour `?:`, `&&` et `||`, chaque
  opération suivant exactement la règle de l'ancien évaluateur.

Une liste de boucle en cases (`lmap … {expr …}` rend une liste en cases de doubles) ou un `lseq`
d'entiers se lit comme une colonne, sans un objet par élément. `::tcl::unsupported::mapreport`
dit le programme (`program blocks` …). `TCL_TYPE_NOLINEAR=1` revient à l'arbre, et
`TCL_TYPE_NOBLOCK=1` aux programmes sans blocs (pour comparer). Instructions par élément (callgrind,
1 000 éléments) :

| corps | v18m avant | maintenant | boucle ordinaire |
|---|---|---|---|
| `set s [expr {$s + $a(x)*$a(y)}]`, cases | 524 | 92 (blocs) | 1 945 |
| `lindex $P $i 0` … (indices affines), cases | 591 | 173 (blocs) | 14 695 |
| deux cumuls, dont une `sqrt` | 1 359 | 366 (blocs) | 6 073 |
| `if {$x > 500} {incr c}`, sur un `lseq` | 500 | 307 (linéaire) | 846 |
| somme et maximum (`if {$x > $mx} {set mx $x}`) | 1 227 | 453 (linéaire) | 1 283 |

Un corps très léger comme `if {$x > 500} {incr c}`, qui allait un peu moins vite vectorisé
qu'en bytecode, va maintenant 2,8 fois plus vite.

**La boucle `for` comptée (v18m).** Dans une procédure,

    for {set i A} {$i OP B} {incr i ?K?} corps

avec `OP` l'un de `<`, `<=`, `>`, `>=`, `B` un entier écrit, `$n` ou `[llength $L]`, `K` un entier
écrit du signe qui fait avancer la boucle, et un corps vectorisable qui n'écrit ni `i` ni la
borne, est d'abord essayée comme `foreach i [lseq A … K] corps` ; `i` vaut ensuite sa valeur
de sortie (la première qui ne passe plus le test), comme après la boucle ordinaire. Toutes les
voies servent (simple, complexe par blocs, flottante, linéaire, indices affines). Le départ est
exécuté d'abord, `A` peut donc être n'importe quoi ; `i` et `B` doivent alors être des entiers
(un départ `0.5`, une borne `100.5` : la boucle ordinaire, et son message). Une borne
calculée (`$n-1`), un pas variable, un corps qui écrit `i` ou la borne : la boucle ordinaire.

Avec la TIP 759, le départ et le pas s'écrivent aussi en expressions :

    for {(i = 0)} {$i < [llength $L]} {(i = $i + 1)} {…}
    for {(i = 299)} {$i >= 0} {(i = $i - 3)} {…}

Le pas peut être `(i = $i + K)`, `(i = $i - K)` ou `(i = K + $i)`, K un entier écrit ; le départ
`(i = A)` compte comme `set i A` pour connaître le nombre de tours à la compilation. Un pas
`(i = $i * 2)` n'est pas une boucle comptée : la boucle ordinaire.

Une limite de commandes ou de temps sur l'interpréteur (`interp limit`) rend la main à la
boucle ordinaire, qui les compte et les vérifie à chaque tour (`for`, `foreach`, `lmap`, et les
corps en ligne droite).

**Les boucles imbriquées (v18m).** Un `lmap` dont le corps est un pli :

    lmap cb $T {
        set s 0.0
        foreach x $ra y $cb {set s [expr {$s + $x*$y}]}
        set s
    }

(une ou plusieurs valeurs de départ `set s NOMBRE` ou `set s $v`, une boucle `foreach` dont les
listes sont la variable de la boucle extérieure — une ligne — ou des listes fixes, un corps
intérieur flottant, puis `set s`) se fait d'un trait : les lignes sont rassemblées une fois en
un tableau de doubles, le corps intérieur compilé une fois (le programme flottant, par blocs
s'il s'y prête), et chaque pli intérieur se fait sans interprète ni objet par tour. Les
variables valent ensuite ce qu'elles vaudraient après la boucle ordinaire. Toutes les valeurs
doivent être des doubles (un départ `set s 0` entier, une ligne d'entiers : la boucle
ordinaire) ; les lignes peuvent être en cases. Produit de matrices `lmap ra $A {lmap cb $T
{…}}` (meilleur de 5) :

| n | boucle ordinaire | chaque pli seul | imbriquée |
|---|---|---|---|
| 8 | 121 µs | 127 µs | 27 µs |
| 16 | 692 µs | 521 µs | 82 µs |
| 32 | 4 480 µs | 2 124 µs | 324 µs |
| 64 | 31 852 µs | 9 484 µs | 1 764 µs |

Au-dessous de 12 éléments en tout (lignes × colonnes), la boucle ordinaire : mesuré, un 3×3
(9) va aussi vite d'une façon que de l'autre (9,9 contre 10,0 µs), un 4×4 2,4 fois plus vite
(21,1 contre 8,7 µs) — les transformations affines de l'espace en coordonnées homogènes
(rotation, translation : composition de deux 4×4, ou une 4×4 appliquée à un point). Pour un
3×3 fixe, l'écriture déroulée en ligne droite (`matmul@ari`, 1,3 µs) reste la meilleure. `mapreport` dit
`pass nest` ; `TCL_TYPE_NONEST=1` l'éteint. Pas encore : un `foreach` extérieur qui collecte
par `lappend`, les boucles `for` imbriquées de l'écriture naïve.

Seuils, mesurés en comptant l'essai lui-même : 12 tours pour un corps flottant qui lit par
indice, 28 sinon. Avec un départ et une borne écrits (`for {set i 0} {$i < 5} …`), le nombre
de tours est connu à la compilation et une boucle trop courte ne fait aucun essai ; avec une
borne en variable, une boucle trop courte paie l'essai (environ 2 000 instructions, 15 % d'une
boucle de 4 tours). À 200 tours (instructions par appel) : lecture par indice 309 k → 46 k,
`if {[lindex $L $i] > 3.0} {incr c}` 222 k → 110 k, `s + $i*$i` sur des entiers 206 k → 114 k.
Demande un patch du noyau (`noyau/for-compte-vectorise.patch`, dans `TclCompileForCmd`).

**Ce que le chemin sait de lui-même (v18m).** Le lecteur de chemins applique la même méthode.
`::tcl::unsupported::pathprofile INDEX ?TYPE?` tire le profil de la compilation du chemin
(l'ensemble de chemins et sa forme) et, si on le donne, du type *déclaré* du conteneur. Le type
est un contrat, toujours vrai : rien n'est deviné de la valeur. `INDEX` est le texte écrit dans
`$nom(…)`. Ses substitutions (`$i`, `[(…)]`, `[expr {…}]`, `[cmd]`) y sont repérées comme Tcl le
ferait et restent opaques, comme à l'exécution ; leur profil dit ce qu'elles lisent.

Le profil donne :
* `shape` : `scalar`, `column`, `columns`, `window`, `tuple` ou `nested`, et `count`, le nombre
  de chemins ; `tree` donne leur imbrication ;
* pour chaque chemin, le rôle de chaque pas (`index`, `all`, `range`, `window`, `field`, `key`,
  `variant`, et `(substituted)` s'il vient d'une substitution), le type rendu et `step`, le pas
  d'une tranche ;
* `read`, ce que la disposition permet, par chemin et pour le pire des chemins :
  * `scalar` : une seule valeur ;
  * `cells stride S offset O double(64)` : des cases à pas et décalage fixes, lisibles sans
    objet (une liste déclarée en cases) ;
  * `elements` : les éléments tels quels (en cases si la valeur l'est) ;
  * `gather` : le reste du chemin lu sur chaque objet, pour une liste de produits en objets ;
  * `per element` : un pas variable après la colonne ;
* `reads` et `substs` : les variables lues par les substitutions, et pour chacune son genre
  (`var`, `array element`, `expr` avec `pure`, ou `command`, toujours impure).

    ::tcl::unsupported::pathprofile *.(x,y) polyc
    ;# shape columns count 2 read cells … *.x … read {cells stride 16 offset 0 double(64)}
    ;#                                     *.y … read {cells stride 16 offset 8 double(64)}
    ::tcl::unsupported::pathprofile {[(($i+1) % $n)].y} polyc
    ;# shape scalar … reads {i n} substs {{text {[(($i+1) % $n)]} kind expr pure 1 reads {i n}}}

Un champ substitué (`*.$f`) dans des cases dont tous les champs sont scalaires donne `cells stride
S, offset at run time` : le décalage n'est connu qu'à l'appel, une fois pour toute la boucle.
`::tcl::unsupported::storage VALEUR` dit comment le contenu d'une valeur est rangé (`cells`,
`cells view`, `cells element`, `objects view`, `list`, `other`). Il sert à confronter le profil à
la lecture réelle. Diagnostic seul, comme `exprprofile` : c'est la première étape d'un plan où
`scriptprofile` saura lire les chemins (`$a(x)` sur une variable de boucle, `lindex $P $i` avec
`i` sur `lseq`), puis où la vectorisation complexe lira directement ce que le profil décrit.

**Ce que le type affirme (v18m).** Un type ne change jamais : il ne se redéfinit pas, et il ne
peut nommer que des types déjà déclarés (ou lui-même). Ce qu'il affirme se calcule donc une fois,
à la fin de `type def`, forme compacte comprise, ou à la première demande pour un type anonyme
(`list.double` écrit en ligne). Ce profil est rangé dans le type et n'est jamais invalidé.
`::tcl::unsupported::typeprofile TYPE` le montre :
* `kind`, et `nominal`, `under`, `formOf` ;
* `numeric` : `simple` (un nombre, rien d'autre à vérifier : il s'écrit sur place, et
  l'accumulateur se vectorise) ou `refined` (prédicat, bornes, taille de bits…) ;
* `predicates` et `predicate` : chaque prédicat, de ce type et de ceux qu'il restreint, avec sa
  forme : `numeric` (il se traduit en nombres bruts, comme un corps de boucle) ou `script` ; et
  les globales qu'il lit (`$::max`) ;
* `loop` : rendu nu ou typé par une boucle ; pour une liste, `elemLoop`, la règle de ses
  éléments ;
* `recursive` : un cycle est atteignable (`arbre`, `list.arbre`) ; un tel type n'a pas de cases ;
* `cells` et `leaves` : la disposition en cases comme élément (pas, et pour chaque feuille son
  décalage, son genre et sa taille), ou `none` ;
* pour une liste, `elem`, `length` (`list(3)`, `list(1:4)`) et `storage` : `cells` si la liste ou
  son élément est déclaré en cases, `objects (cells possible)` sinon quand l'élément a une
  disposition, `objects` ;
* pour un produit, `fields` (nom, type, première feuille, nombre de feuilles, décalage),
  `fieldsScalar` (chaque champ tient dans une feuille : un champ substitué `*.$f` se lit alors à
  décalage connu à l'appel) et `fieldsSame`.

    type def obj {{double}x; {double}y; {int(s,32)}k}
    ::tcl::unsupported::typeprofile obj
    ;# kind product … numeric … cells {stride 24 leaves 3}
    ;# fields {x double {leaf 0 leaves 1 offset 0}} … {k int(s,32) {leaf 2 leaves 1 offset 16}}
    ;# fieldsScalar 1 fieldsSame 0

Le code lit ce profil au lieu de recalculer : l'écriture sur place d'une variable `{double}` ou
`{mm}`, et les accumulateurs typés des boucles vectorisées, suivent maintenant une seule règle
(`numeric simple`). Il y en avait deux, presque identiques : celle des boucles ne regardait pas
les méta-types.

**Où est la falaise : `-report` et `mapreport`.** Les voies rapides se
retirent sans rien dire quand elles ne peuvent pas rendre le même résultat ;
le calcul reste juste, mais beaucoup plus lent. Deux moyens de voir ce qui
s'est passé (v17y).

`type map -report varName …` (en première option) fait le calcul comme
d'habitude et range dans `varName` un dictionnaire, même si la commande
échoue :

    type map -report r -in pl((0,1)::2) {x y} {($c*$x - $s*$y, $s*$x + $c*$y)}
    # elements 100000
    # inputs   x {cells double(64) stride 16} y {cells double(64) stride 16}
    # body     {vectorized double} {vectorized double}
    # pass     single
    # vectorized simple
    # blocks 200000  elementwise 0  expr 0
    # write    direct
    # why      {}

* `inputs` : chaque variable et la forme de sa colonne (`cells …` avec le
  pas en octets, `objects`, `objects view stride N`).
* `body` : pour chaque composante, `vectorized double`, `vectorized int`,
  `vectorized double int`, ou `expr: …` avec la raison (`not vectorizable near
  "foo($y)"`, `variable "k" is not a number`).
* `pass` : `single` (le tuple en une passe), `per-component`, `tuple by
  expr` (le corps entier, élément par élément), `column`, `fold`, `reduce`,
  `script` (le corps pur d'un `foreach`, v18l).
* `vectorized` : `simple` (d'un seul pli, par blocs), `complex` (pli par
  pli) ou `no` (tout par `expr`).
* `blocks`, `elementwise`, `expr` : les évaluations faites par blocs, une à
  une en C, et par `expr` (une par élément et par composante).
* `write` (avec `-in`) : `direct` (bloc par bloc dans des cases neuves),
  `direct (copied first)`, `columns into cells`, `columns into objects`,
  `set (by the path, each value checked)`.
* `why` : la première raison pour laquelle une voie plus rapide n'a pas
  servi (`single pass: element 3 is not a double in every input`, `direct
  write: target: overlapping columns`, `element 3: x = "abc" is not a
  number, by expr`), vide si rien ne s'est retiré.

`::tcl::unsupported::mapreport on|off|clear|get` tient le même relevé pour
tout un programme, par lieu d'appel (procédure et ligne, ou fichier et
ligne) : `type map`, et les `foreach`/`lmap` candidats du registre, avec
la raison d'un refus (`declined: short lists`, `declined: the expression
is not in the vectorizable subset`, `declined: an element errs: the ordinary
loop, from the start`…). `get` rend un dictionnaire lieu → statistiques
(`calls`, `pass …`, `vectorized …`, `elements`, `blocks`, `elementwise`, `expr`,
`write …`, le premier `body` et le premier `why` vus à ce lieu) :

    ::tcl::unsupported::mapreport on
    run-my-program
    dict for {where st} [::tcl::unsupported::mapreport get] {puts "$where: $st"}
    # ::normalize line 3: command {type map} calls 200 {pass column} 200 ...
    #     body {{expr: variable "k" is not a number}}

Une boucle qui n'a pas la forme d'une boucle vectorisable n'est pas
relevée (elle ne l'a jamais été). Une boucle compilée en ligne, en bytecode (corps
littéral dans une procédure), dont l'expression sort du sous-ensemble
vectorisable est compilée en boucle ordinaire dès ce moment : elle n'est pas relevée
non plus ; `type map -report` sur la même expression dit pourquoi. Sans
relevé demandé, le coût est un test par appel.

Avec `-sum`, `-min` et `-max`, des résultats entiers restent en cases
(entiers de 64 bits) le temps du calcul : `type map -sum {v} $octets {($v)}`
40 → 4,7 ms pour un million. `type map` lui-même rend toujours une
`list.int` d'objets (un `int` peut être un grand entier : il n'a pas de
forme en cases) ; les petits entiers y sont partagés (23 → 12 ms).

Une tranche d'une liste en cases remplie d'une même valeur
(`set s($j:end:$i) 0`) est vérifiée et codée une fois, puis recopiée de
case en case : le crible d'Ératosthène sur un million d'octets en cases
prend 2,5 ms en tout (créer 0,0, cribler 2,3, compter 0,2 : `s + $v`
sur des entiers de 8 à 32 bits en cases se somme d'un trait), contre 125 à
180 ms pour une liste ordinaire et `lset` ; comparaison avec d'autres
langages : `exemples/crible/COMPARAISON.md`.

**type repeat.** `type repeat T N ?valeur?` rend une liste `list.T` faite
de `N` fois la valeur ; `type repeat -into L N ?valeur?` rend une valeur du
type de liste `L` (son élément, sa longueur fixe vérifiée) :

    set s [type repeat int(u,8) $N 1]          ;# 0,1 ms pour un million
    type repeat double 3                       ;# 0.0 0.0 0.0
    type repeat pt 2 {1 2}                     ;# {1.0 2.0} {1.0 2.0}
    type repeat list.int 3 {1 2}               ;# list<list<int>>
    type def {-compact}octets list.int(u,8)
    set s [type repeat -into octets $N 1]      ;# de type octets, sans cast

Sans `-into`, le premier argument est toujours le type de l'élément (comme
`lrepeat`, qui prend un élément) ; avec, le type de la liste à remplir.
La valeur est vérifiée une fois contre l'élément. Le résultat est toujours
rangé en cases quand l'élément en a une forme (entiers et flottants de
taille fixe, produits de ceux-ci), sans qu'il faille `-compact` : la
valeur est codée dans la première case et les autres sont remplies d'un
bloc, sans liste intermédiaire ; sinon la liste partage le même objet.
Sans valeur : le zéro de l'élément (`0`, ou `0.0` pour un flottant) ; une
valeur est demandée pour un autre élément (chaîne, produit).
`type cast` d'une liste qui répète le même objet (`lrepeat`) code de même
l'élément une fois.

**Typé.** Les variables peuvent se déclarer comme les paramètres d'une
procédure, et le corps peut dire ce qu'il rend :

    type map {{double}x; {double}y} $pl((0,1)::2) \
        {{double}u; {double}v}{($c*$x - $s*$y, $s*$x + $c*$y)}
    type map {{double}x} $L {double}{($x * 2)}
    type map {{double}x; {double}y} $cols {{double}y; {double}x}{}

- Une signature d'entrée (un `{T}nom` ou un `;`) : ses champs sont les
  variables ; chaque colonne est vérifiée, ou rangée dans `list.T`, une
  fois à l'entrée, comme un argument (`type map: column "x": expected
  floating-point number but got "abc"`). Le calcul suit alors les types
  déclarés : avec `{double}`, `$x / 2` divise en flottants, et `$x / 0.0`
  vaut `Inf` comme dans `expr`.
- Un corps annoté `{T}{(…)}` : `T` est le type de ce que le corps rend à
  chaque élément. Un scalaire : une colonne `list.T` (avec `-sum`, `-min`,
  `-max`, un `T`). Un produit écrit en ligne (`{{double}u; {double}v}`) :
  une colonne par champ, que le tuple du corps remplit dans l'ordre, prête
  pour `set out((0,1)::2) {*}[…]`. Un produit nommé (`{point}`) : une
  `list.point`. Chaque colonne est rangée dans le type de son champ (des
  doubles dans un `{int}` : `type mismatch`, comme une affectation).
- Un corps vide annoté `{T}{}` : la projection, par les noms ; les champs
  de `T` sont pris parmi les variables d'entrée (choisis, réordonnés,
  convertis ; pas renommés : un nom absent est une erreur).
- Sans annotation nulle part : `type map` comme avant (le sens d'`expr`).

Les composantes d'un tuple sont vectorisées chacune (calculées par blocs)
quand elles le peuvent ; sinon le corps entier est évalué par `expr`,
élément par élément, puis ses tuples rangés en colonnes. Quand toutes les
composantes se calculent en flottants (entrées en cases ou en objets
doubles, valeurs fixes flottantes, aucun résultat non fini), le tuple se
fait en une passe : chaque bloc de 256 éléments est lu une fois, puis les K
expressions tournent dessus, chacune dans sa colonne (v17x). Sinon, une
passe par composante, avec le même résultat. Avec `-in` sur une liste en
cases de doubles, chaque bloc est écrit aussitôt à son pas dans des cases
neuves, installées à la fin (rien n'a changé en cas d'erreur). La rotation
d'une polyligne de 100 000 sommets en `type map -in` : 0,98 → 0,36 ms.

Exemple : `exemples/tcllib_geometry/vectorise.tcl` réécrit l'aire, la
longueur, la translation, la rotation et la boîte englobante d'une
polyligne (liste plate x1 y1 x2 y2 ...) avec des fenêtres
(`$pl((0,1,2,3)::2)`, `$pl((0,1)::2)`), `type map -sum` et l'écriture de
colonnes. Coordonnées double, 100 000 sommets, par rapport à geometry.tcl
typé : aire ×5,9, longueur ×7,1, translation ×2,8, rotation ×3,9, boîte
×3,2 ; en `num` : ×4,6, ×4,0, ×2,0, ×1,9, ×2,4.
`exemples/tcllib_geometry/COMPARAISON.md` compare la chaîne entière en dix
variantes (Tcl nu, typé scintillant ou de bout en bout, en Tcl, vectorisé
ou en C, en objets ou en cases), un principe par variante : ×0,5 pour le
Tcl typé élément par élément, ×33 pour le Tcl typé vectorisé en cases, ×45
pour le C en cases.

## Formes d'un type : `type def T DÉF {-compact}F`

    type def poly list.double {-compact}polyc

`poly` et `polyc` sont le même type sous deux dispositions (objets Tcl, ou
cases contiguës pour le C). Une forme entre telle quelle là où le type est
attendu (`{poly}p`, `set {poly}x`, réaffectation) ; entrer dans la forme est
un contrat écrit : `{polyc}p` refuse un `poly` (« use an explicit cast »),
et `type cast` passe de l'une à l'autre sans règle. Exemple de bout en bout :
`exemples/tcllib_geometry/e2e.tcl` (polygone typé une fois en `polylinec`,
puis translation, rotation, aire, longueur, boîte : environ 6 fois plus
rapide qu'en objets pour 100 000 sommets).

Vues : une tranche à pas d'une liste en cases (`$L(1::2)`) ou une colonne
d'une liste en cases de produits (`$P(*.x)`) est une vue sur les mêmes
cases (base, début, pas, nombre), sans copie ; la base partagée est copiée
avant toute écriture. `TCL_TYPE_NOVIEW=1` les remplace par des copies (pour
comparer).

Lire une case dans une expression (v18m) : `$M(1.2)`, `$P(3.x)` sur une
variable typée en cases lisent le nombre dans la case, sans fabriquer la
ligne ni l'élément. Le chemin suivi dans la disposition (rang, puis champs
ou rangs) est gardé, par fil et par texte de chemin, pour chaque disposition
de cases : une expression qui relit `$M(0.0)`, `$N(1.2)`… ne refait ni le
découpage du texte ni la marche (environ 350 instructions par lecture au lieu
de 1 100) ; seul le rang est revu contre la longueur de la liste. Un produit
de matrices 3×3 écrit en une expression (`proc {matrix}matmul@ari
{{matrix}M; {matrix}N} {((…), (…), (…))}`, 54 lectures) passe de 9,6 à
5,6 µs ; sans le retour typé, de 8,3 à 3,5 µs. Le retour typé, qui refait
les cases en passant par le texte, en prend maintenant la plus grande part.

**Corps en ligne droite (v18m).** Une procédure typée dont le corps est une
seule expression, un tuple (ou des tuples imbriqués) de la forme du type de
retour, s'exécute sans objet intermédiaire quand :

* le type de retour est une liste de longueur fixe déclarée en cases
  (`{-compact}`), dont les éléments ne contiennent que des flottants
  (`double`, `double(32)`, produits et `list(n)` de ceux-ci) ;
* chaque feuille du tuple est un calcul en flottants (le sous-ensemble de
  `type map` : `+ - * /`, parenthèses, fonctions connues, constantes
  flottantes) sur des lectures `$P(i.chemin)` à chemin littéral (P un
  paramètre déclaré en cases) et sur des paramètres `{double}`.

    type def {-compact}matrix list(3).list(3).double
    proc {matrix}matmul@ari {{matrix}M; {matrix}N} {(
        (($M(0.0) * $N(0.0) + $M(0.1) * $N(1.0) + $M(0.2) * $N(2.0)), …),
        …)}

À l'appel, après la liaison des arguments, les entrées sont lues dans les
cases, chaque feuille calculée en doubles, et le résultat écrit directement
dans des cases neuves du type de retour. Le produit 3×3 ci-dessus passe de
9,6 µs à 1,3 µs (un `lassign` déroulé sur des listes ordinaires : 2,5 µs).
Le corps reste la référence : au moindre écart à l'appel (une entrée qui
n'est pas dans ses cases, un résultat non fini, une division par zéro, une
trace d'exécution), il s'exécute comme avant ; il est pur, rien n'est à
défaire. Une constante entière dans une feuille (`1/2*$x`, `$x*$k` avec
`{int}k`) la laisse au corps : la division entière ne se traduit pas.

`::tcl::unsupported::straight PROC` dit si une procédure s'exécute ainsi :
`1 inputs 18 parts 9 ops 45` (entrées, feuilles du tuple, opérations après partage), ou
`0 why …` avec la partie refusée :

    ::tcl::unsupported::straight cmd
    # 0 why {this part is not a float computation on cells or {double}
    #   arguments} part {[expr {$V(2)*2}]}

`TCL_TYPE_NOSTRAIGHT=1` l'éteint (pour comparer). Demande un patch du noyau
(`noyau/procs-ligne-droite.patch` : l'appel dans `TclNRInterpProcCore`).

**Le graphe vient de l'analyseur d'expr (v18m).** Quand le corps d'une procédure typée est
compilé comme une expression, son **graphe de forme** est fait au même moment, de la lecture
même du corps (`Tcl_ParseExpr`), et gardé avec le bytecode (AuxData) : les instructions
(`MOTIF = VALEUR`), les calculs (partagés), les références (`$x`, `$x(chemin)`), les appels
(`[f …]`), le tuple rendu — ou bien pourquoi il n'y en a pas, avec le morceau en cause écrit
sous sa forme canonique (`part {(${a} < ${b})}`, `part {round(${a})}`, `part {{x}}`). Le graphe
est fait depuis l'arbre canonique de l'expression (celui de `::tcl::expr::parse`) : deux
sous-expressions de même forme canonique, dans une même instruction, sont un seul nœud. Il ne dépend pas des types : au premier
appel, puis à chaque redéfinition d'un type ou d'une procédure développée, il est lié aux
types des paramètres et du retour, et donne le programme exécuté. Pas de corps compilé comme
une expression (des blancs après la parenthèse fermante : le corps lui-même échoue), pas de
ligne droite. Demande le patch `noyau/procs-graphe-forme.patch` (l'appel dans la compilation
du corps).

**Expressions canoniques (v18m, `::tcl::expr`).** Ce que la liste canonique fait pour une
commande, l'arbre canonique le fait pour `expr` (document « Canonical expressions », novembre
2026). `::tcl::expr::parse EXPR` rend l'arbre de triplets, lu par l'analyseur d'`expr` lui-même ;
`::tcl::expr::format ARBRE` en écrit la forme canonique, entièrement parenthésée, chaque feuille
protégée ; `::tcl::expr::literal VALEUR` fait la feuille d'une valeur (`{valeur}`, ou `"…"`
échappé), qui ne sera jamais relue comme du code.

    ::tcl::expr::parse {$a > 3 ? $a * $b : -$b}
    # {{${a}} > 3} ? {{{${a}} * {${b}}} : {{} - {${b}}}}
    ::tcl::expr::format [::tcl::expr::parse {$a + max($b, 3) * 2}]
    # (${a} + (max(${b}, 3) * 2))
    set t [list [::tcl::expr::literal {[exit]}] eq [::tcl::expr::literal x]]
    expr [::tcl::expr::format $t]              ;# ({[exit]} eq {x}) → 0, rien n'est exécuté

L'arbre : `{}` (rien : la gauche d'un unaire, les arguments de `rand()`) ; une feuille, son
texte canonique (`${a}`, `${A(k)}`, `{x y}`, `16`, `0x10`, `"[cmd]"`, `"$a$b"`) ; un nœud
`{L op R}`. Unaire `{{} - X}`, appel `{{} max ARGS}`, liste (TIP 759) `{{} () ELEMENTS}`,
arguments et éléments en chaîne de `,`, ternaire `{C ? {A : B}}`. Un nombre garde son texte
(`0x10` n'est pas `16` pour `eq`), une chaîne est mise entre accolades, une commande et une
chaîne à substitutions entre guillemets ; un nom nu seulement à gauche de `=` ou à droite de
`is`. Garanties (vérifiées sur la suite et au hasard) : `parse [format $t]` rend `$t`, et
`expr [format [parse $e]]` donne la valeur de `expr $e`. `format` refuse un arbre faux : une
feuille qui n'est pas une seule opérande protégée (`[exit]`, `exit`), un opérateur inconnu, un
nœud de deux éléments (`value "{${a}} +" matches no variant of exprtree`).

**Procédures vectorisées (v18m).** Un `lmap` dont le corps est un seul appel d'une procédure
typée en ligne droite, la variable de boucle passée en argument, est vectorisé : le graphe de
la procédure (avec ce qu'elle développe) est calculé par blocs de 32 éléments, nœud par nœud
sur tout le bloc, sans appel par élément ; chaque résultat est fait comme la procédure le
rendrait.

    type def mat3s list.mat3
    set {mat3s}FT {*}$Fs                       ;# une collection typée, faite une fois
    lmap F $FT {vonmises $F $lambda $mu}       ;# 1 000 points : 0,49 ms, contre 7,6 ms

Les autres arguments sont des variables (lues une fois) ou des nombres flottants écrits. Le
sens de la boucle est gardé : chaque élément doit entrer tel quel dans son champ (une valeur
typée de ce type même, comme les éléments d'une collection typée ; un nombre flottant pour un
`{double}`) ; au moindre écart — une liste nue, un élément d'un autre type, un entier, une
variable absente, un calcul refusé (division par zéro), une trace sur la procédure ou sur une
des variables — rien n'est fait et la boucle ordinaire s'exécute (avec ses erreurs). À la
fin, la variable de boucle vaut le dernier élément. La procédure doit exister (et être typée)
quand la boucle est compilée. `TCL_TYPE_NOVECLOOP=1` l'éteint.

**Le graphe du corps de lmap (v18n).** Plus généralement, le corps d'un `lmap` qui appelle des
procédures typées en ligne droite devient lui-même un graphe : une expression entre
parenthèses, ou une seule commande (lue comme `([commande])`). Les procédures y sont
développées et partagent leurs calculs ; plusieurs listes avancent ensemble ; les autres
variables lues le sont une fois et valent la même chose sur toutes les voies.

    lmap F $FT {( [vonmises $F $lambda $mu] / $sy )}          ;# 1 000 points : 0,51 ms, 1,2 ms en boucle
    lmap F $FT {invariants [hooke [green $F] $lambda $mu]}    ;# toute la chaîne : 0,54 ms, 2,7 ms
    lmap u $UT v $VT w $WT {( [dot [cross $u $v] $w] * $k )}  ;# trois listes : ×7,7
    lmap u $UT v $VT {( [dot $u $v] + [dot $v $u] * [dot $u $u] )}   ;# partagé : ×11

Chaque variable (de boucle ou lue) devient un champ du type de sa valeur : une valeur typée
réglée (les éléments d'une collection typée), ou `double` pour un flottant nu ; tous les
éléments d'une liste doivent être de ce même type. Le résultat est celui de la procédure
appelée quand le corps est un appel (`[add …]` rend un `v3`), sinon un flottant neuf, comme
`expr` ; un corps qui rendrait un opérande tel quel (`max(…)`, `$x`, `?:`) est laissé à la
boucle ordinaire, de même que les procédures non typées, un entier là où un flottant est
attendu, des listes de longueurs diverses, une trace.

Le corps peut nommer ses étapes (affectations de la TIP 759, motifs compris) :

    lmap F $FT {( E = [green $F]; S = [hooke $E $lambda $mu]; d = [invariants $S]; $d(3) / $sy )}
    lmap u $UT v $VT {( (a,b,c) = $u; d = [cross $u $v]; [dot $d $v] + $a*$b - $c )}

Le corps d'un `lmap` s'exécute dans la portée de l'appelant : ces noms y sont de vraies
variables, et après la boucle ordinaire elles valent ce que le dernier tour leur a donné.
La voie graphe fait de même : après le calcul par blocs, le corps est exécuté une fois sur le
dernier élément, et chaque variable reçoit exactement ce qu'elle aurait reçu (`( s = E; $s )`
rend la valeur de `E`). Restent à la boucle ordinaire : un nom lu avant d'être affecté
(`s = $s + …` : un pli, l'état d'un tour lu au suivant), l'affectation d'une variable de
boucle, une variable affectée qui porte une trace, un contrat déclaré (`{double}s`), ou un
type adopté à prédicat (chaque tour serait vérifié). Une variable typée par adoption (elle
tient une valeur typée) est admise : variable de boucle, elle prend le type du dernier
élément, comme avec `foreach` ; variable affectée, son type sans prédicat reçoit à chaque tour
une valeur du même type.

Une boucle imbriquée dont les listes intérieures ne dépendent pas de la boucle extérieure —
une matrice appliquée à beaucoup de points — est faite d'un seul graphe :

    lmap p $points {lmap row $R {( [dot $row $p] )}}                       ;# 1 000 points : ×3,5
    lmap p $points {lmap row $R {( $row(0)*$p(0) + $row(1)*$p(1) + $row(2)*$p(2) )}}   ;# ×17

Le graphe est celui du corps intérieur ; chaque voie est une paire (élément extérieur,
élément intérieur), et les blocs de 32 parcourent toutes les paires. Les listes intérieures
sont des variables (`$R`), lues une fois, typées comme les autres (une `list.v3`, ou une
matrice en cases) ; une liste qui dépend de la boucle extérieure (`lmap c $p {…}`), ou nue,
laisse la boucle ordinaire. Le résultat est la liste des listes intérieures, comme la boucle
l'aurait faite ; après, le corps extérieur est exécuté une fois sur le dernier élément, ce qui
donne aux variables intérieures et affectées leur dernière valeur. Le corps intérieur n'a pas
besoin d'appeler une procédure.

**foreach et ses plis (v18n).** Le corps d'un `foreach`, une expression TIP 759, peut cumuler :

    set s 0.0; set m -1e9
    foreach u $UT v $VT {( t = [dot $u $v]; s = $s + $t; m = max($m, $t * 2) )}

Les instructions `s = $s + E`, `s = $s * E`, `s = min($s, E)`, `s = max($s, E)` (et leurs
miroirs `E + $s`, `min(E, $s)`…) sont des plis, quand `E` ne lit pas `s`. Le graphe calcule
les `E` de tous les éléments par blocs, puis les plis sont appliqués dans l'ordre des
éléments : chaque addition est celle de la boucle, le résultat est le même au bit près (pas
de réassociation). Après, chaque état reçoit la valeur d'avant le dernier tour, et le corps
est exécuté une fois sur le dernier élément : toutes les variables ont la valeur que la
boucle leur aurait laissée. 1 000 éléments : `( s = $s + [dot $u $v] )` 0,67 → 0,13 ms ;
deux plis et un intermédiaire 0,86 → 0,15 ms ; somme et maximum de von Mises 1,8 → 0,52 ms.

Restent à la boucle ordinaire (ou à la voie des corps de la v18l) : un état lu ailleurs que
dans son pli (`t = $s * 2`), affecté deux fois, absent, non numérique, à contrat (`{double}s`),
ou entier au-delà de 2⁵³ ; `s = $s - E` (pas un pli de cette liste) ; `min`/`max` d'un `E` qui
n'est pas un calcul neuf (`min($m, [dot …])` rendrait l'objet typé de l'appel) ; un état qui
deviendrait infini. Le corps doit appeler au moins une procédure typée (sinon c'est la voie
des corps de la v18l). Les formes classiques (`set s [expr {…}]`, `incr`) n'y passent pas :
c'est la prime de la TIP 759.
Au moindre écart, rien n'est fait : la boucle ordinaire s'exécute, avec son résultat et ses
erreurs ; à la fin, chaque variable de boucle vaut son dernier élément. Le graphe est refait
si une procédure développée est redéfinie, ou si les types des valeurs changent.
`TCL_TYPE_NOGRAPH=1` éteint cette voie seule ; `::tcl::unsupported::veclast` rend le nom de la
voie qui a fait la dernière boucle vectorisée (`graph`, `procs`, `nest`, `typemap`, `script`)
et l'oublie.

Le raccourci de la TIP 759 imbriqué, `[( E )]`, vaut `E` : dans une expression
(`[( $a + 1.0 )] * 2.0`), en argument d'un appel développé (`[dbl [( $x + 1.0 )]]`), à droite
d'un renommage, ou à une place du tuple rendu (`[( $a, $b )]`). Un `[ ( E ) ]` (avec des
blancs) n'est pas le raccourci : le corps échoue, la ligne droite le refuse.

`::tcl::unsupported::straight -graph PROC` rend le graphe exécuté, lisible par un script :

    ::tcl::unsupported::straight -graph triple       ;# [dot $u [cross $v $w]]
    # inputs {u(0) u(1) u(2) v(0) v(1) v(2) w(0) w(1) w(2)}
    # nodes {{in 0} {in 1} … {* 4 8} {* 5 7} {- 9 10} … {+ 20 21}}
    # leaves 22 inlined {cross dot}

(`{in K}` l'entrée K, `{const X}`, `{neg A}`, `{+ A B}` `-` `*` `/` `**`, `{sqrt A}`,
`{hypot A B}`… sur les nœuds précédents ; `leaves` les nœuds du tuple rendu.)

Le corps peut commencer par des **affectations par tuples** des paramètres, séparées par `;`
dans la même expression :

    proc {matrix}mmt {{matrix}m; {matrix}M} {(
      ((a,b,c),(d,e,f),(g,h,i)) = $m;
      ((A,B,C),(D,E,F),(G,H,I)) = $M;
      ((($a*$A+$b*$D+$c*$G), ($a*$B+$b*$E+$c*$H), ($a*$C+$b*$F+$c*$I)),
       (($d*$A+$e*$D+$f*$G), ($d*$B+$e*$E+$f*$H), ($d*$C+$e*$F+$f*$I)),
       (($g*$A+$h*$D+$i*$G), ($g*$B+$h*$E+$i*$H), ($g*$C+$h*$F+$i*$I)))
    )}

Chaque nom du motif nomme une case du paramètre (`a` = `m(0.0)`, `e` = `m(1.1)`, et pour un
produit le nom du champ : `((p,q),(r,s)) = $S` donne `p` = `S(0.x)`) ; il n'est jamais affecté,
seulement lu là où le tuple rendu le lit. Le motif doit avoir exactement la forme du type du
paramètre (listes de longueur fixe, produits), et ses noms ne doivent pas être des paramètres.
Le produit 3×3 s'écrit ainsi en 245 caractères (hors blancs) au lieu de 457 avec `$M(i.j)`, et
s'exécute en ligne droite à la même vitesse (1,55 µs contre 1,45 ; 7,0 µs sans la ligne
droite).

Une **affectation de confort**, qui n'est qu'un renommage, est reconnue aussi : un nom = une
expression flottante (`det = $a*$e - $b*$d;`), ou un tuple de noms = un tuple d'expressions de
la même forme (`(p,q) = ($a*$d, $b*$c);`, toutes les valeurs prises avant les noms : `(p,q) =
($q,$p)` échange). Le nom désigne le calcul, sans variable à l'exécution ; il peut être
réaffecté (`s = $s*2.0;` : le nouveau calcul). Ni un paramètre (`k = $k*2.0;`), ni un nom d'une
affectation `MOTIF = $param`, ni une valeur entière (`n = 2;`, dont l'arithmétique serait
entière) : le corps s'exécute alors comme avant.
La procédure doit être typée : la ligne droite reste un avantage des types.

**Collections typées en objets (v18m).** Les paramètres et le retour n'ont pas besoin d'être en
cases : toute collection typée de forme fixe faite de flottants convient (`list(3).list(3).double`,
`list(2).point`, un produit `{point}` rendu, une liste de longueur libre `list.list(3).double`
lue par rang). Une entrée en objets se lit par son chemin en rangs, niveau par niveau (une
ligne en cases dans sa case) ; un résultat qui n'est pas en cases est fait en listes de
doubles, puis passe par le même retour typé que le corps ordinaire (même texte, même type,
même rangement). Le gain y est moindre, le retour typé repassant par le texte : produit 3×3
en objets 5,1 → 3,2 µs ; en cases 6,4 → 1,6 µs.
Un paramètre peut aussi être un **produit** de flottants (`{cplx}z` avec
`type def cplx {{double}re; {double}im}`), lu par ses champs : `(a,b) = $z`, ou `$p(a.re)`
pour un produit de produits.

Quand chaque argument est **déjà du type de son champ** (une valeur typée réglée de ce type
même, ou un nombre flottant pour un `{double}`) et que l'appel est simple (que des champs
positionnels, ni options ni défaut à prendre), la ligne droite s'exécute sur les mots de
l'appel, **avant la liaison** : aucune locale n'est créée. Sinon (une liste nue, un entier pour
un `{double}`…), les arguments sont liés et vérifiés comme d'habitude, puis la ligne droite
lit les locales. Un retour produit de flottants simples (`{cplx}`) est fait directement, sans
repasser par le retour typé. Demande le patch `noyau/procs-avant-liaison.patch`.

Les feuilles **partagent leurs calculs** : toutes sont compilées dans un seul graphe, où une
sous-expression identique (même opération, mêmes opérandes ; `$a*$b` et `$b*$a` aussi, `+`
et `*` étant commutatifs au bit près) n'est calculée qu'une fois. On peut donc écrire la formule
du livre telle quelle : l'inverse 3×3 par la comatrice, le déterminant répété dans les 9
éléments, fait 42 opérations au lieu d'environ 160 ; la déformation de Green, symétrique, ne
calcule qu'une fois chaque terme. Les résultats sont ceux du corps, au bit près (mêmes
opérations, même ordre ; l'associativité n'est pas touchée).

**Procédures développées (v18m).** Un appel `[f ARG …]` dans le corps, où `f` est une
procédure typée elle-même en ligne droite, est recopié dans la ligne droite de l'appelant :
ses entrées deviennent les arguments, son résultat des calculs, sans appel à l'exécution. On
écrit les formules du livre une fois, et on les compose :

    type def {-compact}vec3 list(3).double
    type def {-compact}mat3v list(3).vec3
    proc {vec3}cross {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v;
        ($b*$f - $c*$e, $c*$d - $a*$f, $a*$e - $b*$d) )}
    proc {double}dot {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v; $a*$d + $b*$e + $c*$f )}
    proc {mat3}inv3 {{mat3v}m} {( (r0, r1, r2) = $m;
        ((A,B,C), (D,E,F), (G,H,I)) = ([cross $r1 $r2], [cross $r2 $r0], [cross $r0 $r1]);
        det = [dot $r0 [cross $r1 $r2]];
        (($A/$det, $D/$det, $G/$det), ($B/$det, $E/$det, $H/$det), ($C/$det, $F/$det, $I/$det)) )}

`::tcl::unsupported::straight inv3` : `1 inputs 9 parts 9 ops 41 inlined 2` (le second
`[cross $r1 $r2]` est partagé avec le premier). Un appel peut se trouver dans une expression
(`2.0*[dot …]`, pour un résultat `{double}`), à une place du tuple rendu, ou à droite d'une
affectation (`(A,B,C) = [cross …];`, `r = [cross …];` puis `$r(0)`). Les arguments : `$p`,
`$p(chemin)`, un nom de motif (`r1` de `(r0, r1, r2) = $m`), un nom affecté, un flottant écrit
(`2.5`), un autre appel développé.

Le sens du corps est gardé :
* `f` est résolue comme le corps la résoudrait (l'espace de noms de la procédure) ; si elle est
  redéfinie, renommée, masquée, l'appelant est recompilé au prochain appel ; une trace
  d'exécution sur `f` renvoie au corps (qui l'appelle) ;
* chaque argument doit être accepté tel quel par la liaison de `f` : une valeur typée (`$p`,
  `$p(chemin)`, un résultat d'appel) du type même du champ ; une partie de motif (une liste
  nue) de la même forme, en doubles simples ; sinon le corps s'exécute (et y échoue s'il le
  doit : `[cross [l3 $u] $v]`, `l3` rendant un autre type que `vec3`) ;
* le résultat de `f` n'est pas arrondi (pas de `double(32)`) ; pas de récursion.

Une procédure `{double}` (un double simple) s'exécute aussi en ligne droite, seule ou
développée. Un nom de motif peut désigner une sous-structure (`(r0, r1, r2) = $m`), mais pas
se lire par un chemin (`$r1(0)` : le corps ne le permet pas, `variable isn't array`) ; un nom
affecté d'une valeur typée, si (`r = [cross …]; $r(0)`).

Exemples : `exemples/ligne_droite/formules.tcl` — complexes, quaternions (produit de
Hamilton, matrice de rotation), inverse 3×3 par la comatrice, et la déformation d'un solide
(Green-Lagrange, loi de Hooke, invariants et von Mises), chacun comparé à la même formule en
Tcl ordinaire (`lassign`, `expr`, `list`), au bit près.
