# TIP 1 (Annotations) — note de conception, cas d'étude

*6 décembre 2026, soir. Note de travail : les décisions prises, les pistes, ce qui reste à
trancher. Elle précède le texte de la TIP.*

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

## 2. Table de réservation

| Préfixe | Niveau | Sens | Rattachement | État |
|---|---|---|---|---|
| `{*}` | générique | développement d'une liste en mots | Tcl 8.5 | existant |
| `{#}` | générique | mot-commentaire, effacé (scripts et listes) | TIP 401 (L. Hellström) | renvoyé |
| `{\|<}` | générique | « déplacer » : lire la variable et la vider d'un geste (le K) ; la valeur arrive non partagée | lot 764 | proposé |
| `{&}` | générique | référence à une variable (un lien `var`) | lot 764 (`tclVarRef.c`) | proposé |
| `{:}` | générique | étiquette de structure (boucle, branche de `switch`) | à part | réservé (§ 6) |
| `{?}` | à trancher | mot facultatif (disparaît si la variable n'existe pas) / paramètre facultatif | — | réservé |
| `{}` | local | « type vide » : retirer le type, garder les notes | lot 764 | existant |
| `{T}` | local | lu par le contrat du receveur (§ 5) | lot 764 | existant |
| `{/nom}` | local | nomme une partie du receveur : champ, variante, paramètre | lot 764 | existant |
| `{@nom}` | local | note d'instrument (`type debug`) | lot 764 | existant |
| `{-v}` | local | option locale (caractère refusé par la grammaire des types) | lot 764 | existant |
| `{~}` `{eq}` `{==}` | local | sorte de motif : regexp, chaîne exacte, numérique (§ 3) | lot 764 | prototype |
| `{\|}` `{<}` `{>}` `{>>}` `{2>}` `{<<}` | local, `exec` | étape de tube, redirections (§ 4) | lot 764 | proposé |
| `{<}` `{==}` `{>}`… | local, `switch` | branches de comparaison (§ 6) | — | piste |

Écartés : `{=}` (un seul mot : remplacé par `[(…)]`), le texte brut `{"}FIN` (trop de
mécanique ; l'oblique suffit), `{K}` (une lettre : entre en collision avec un type ou une
note).

**Sections** (rappel, 6 décembre après-midi) : `{T{}notes}`, `{T{notes}a{}b}`, `{{}X}`,
`{X{}}`. Le sens d'une section dépend du receveur ; dans une **déclaration de paramètre**,
la section blanche liste les annotations acceptées (§ 3.3).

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

    lsearch $L {~}^a[0-9]+$
    dict keys $d {~}^(nom|prenom)$
    switch $x { {~}^[0-9]+$ {…}  *.txt {…}  {eq}* {…} }

* **Arité constante** : le mot du motif porte l'option. On l'ajoute à toutes les commandes
  à motif sans leur inventer d'options. Un `switch` mélange les sortes.
* Conflit avec une option (`lsearch -exact … {~}x`) : erreur (« pattern kind given twice »).
* Motif littéral : compilé tôt (erreur de syntaxe de la regexp à la compilation) ; `switch`
  et `string match` compilés voient l'annotation et produisent la bonne instruction.

### 3.2 Une annotation que le receveur ne lit pas

Comme une option : **erreur**. `lsort {~}x` →
`lsort: unknown annotation "{~}": must be …`. Une commande qui lit l'annotation la marque
consommée (`Tcl_GetAnnotationFromObj`) ; à la fin de la commande, une annotation locale non
consommée est signalée. Coût nul sans annotation. Sans risque de compatibilité (écritures
nouvelles) ; vaut aussi pour `{-v}`. Raison : sans cette règle, une commande qui ne connaît
pas `{~}` ferait un glob et rendrait un résultat faux sans rien dire.

### 3.3 Les procédures : la signature filtre

    proc chercher {{{}~,eq,==}p} {
        lsearch $::L [annotated $p]     ;# relaie l'objet complet
    }
    chercher {~}^a        ;# accepté
    chercher {<}x         ;# erreur à la liaison : unknown annotation "{<}" for p

* La section blanche d'une déclaration liste les annotations acceptées (grammaire propre :
  signes et noms séparés par des virgules). `{notes}` explicite y est refusé.
* Combinable avec un type : `{string{}~,eq}p`.
* Un paramètre qui ne déclare rien n'accepte aucune annotation locale.
* Vérifié à la liaison des arguments, avec le message d'une commande C.

### 3.4 L'option ne voyage pas ; le type, si

`{~}` est une option du **mot** : elle appartient à l'appel, elle ne traverse ni une
variable ni une procédure (sauf relais explicite, § 3.3). Un motif qu'on range et qu'on
passe est une **valeur typée** : `{regexp{}}^a`, que `lsearch` reconnaît d'où qu'elle
vienne. Les deux coexistent ; c'est la frontière TIP 1 / TIP 2. Le type `regexp` (et une
contrainte de chaîne par expression régulière, `string(~…)`) : plus tard, TIP 2.

### 3.5 Questions encore ouvertes

* La section blanche d'une déclaration **déclare des annotations** (pas de genre `opt` à
  nommer).
* Lire les parties d'un argument annoté dans la procédure : une commande qui « déballe »
  (valeur, type, notes, annotation) dans plusieurs variables, et peut-être une écriture dans
  la signature (en discussion).

### 3.6 Option ou note : la tête et les sections

* **Sens.** Une option s'adresse au receveur, dans cet appel ; elle dit comment utiliser la
  valeur ; lue obligatoirement, elle ne voyage pas. Une note est une propriété de la valeur ;
  elle voyage ; personne n'est tenu de la lire. (Le type : interprété comme une option,
  il devient une propriété vérifiée et unique.)
* **Syntaxe.** `{tête{}notes}mot` : la **tête**, unique, est adressée au receveur (option ou
  type) ; les **sections** portent la forêt des notes.
* **Règle stricte.** Une tête que le receveur ne lit pas est une erreur
  (« unknown annotation »), y compris un nom inconnu. Une note s'écrit dans une section,
  `{{}zz}5`, ou par commande, `[note set zz 5]`.
* **Déballage** : `{tête{notes{type{val}}}}`, en omettant les couches inutiles ; relais sans
  ambiguïté (la tête en tête, les notes en section).

### 3.7 L'annotation substituée : `"…"mot`

Aujourd'hui `"abc"x` est une erreur (« extra characters after close-quote ») : seconde zone
libre. Comme dans Tcl, les accolades gardent le texte, les guillemets substituent :

    set y "$unite"$x            ;# le type vient d'une variable
    set v "{}couleur=$c"$x      ;# une note à valeur substituée
    lsearch $L "$sorte"$motif   ;# relayer une option déballée

Remplace `annotate $T $v` dans la plupart des usages ; permet de retirer l'exception v18j
(`=$nom`, `=[script]` substitués dans un préfixe entre accolades). Préciser dans la TIP que
`"a"b` ne concatène pas (contrairement au shell).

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
ne peut pas trancher des contradictions insolubles ; c'est au développeur de dire ce qu'il
attend, étape par étape :

    {|{}quote=msvcrt}prog args              ;# règles C de Microsoft (le défaut)
    {|{}quote=cmd}script.bat args           ;# pour cmd.exe : métacaractères neutralisés
    {|{}quote=cmd,percent=keep}x.bat %PATH% ;# … en laissant %var% s'étendre
    {|{}quote=raw}prog $ligne               ;# la ligne passée telle quelle

(Anciennes demandes du même ordre : une option `-noquote`, proposée sur le wiki.)

### 4.2 La forme : `{|}` en tête de chaque étape

    set top [{|}cut "-d " -f1 access.log \
             {|}sort {>}trie.txt \
             {|}uniq -c \
             {|}sort -rn {>}top.txt {>}@result]

* Le premier `{|}` remplace `exec` (annotation du premier mot, § 5 bis). Une étape va d'un
  `{|}` au suivant ; ses autres mots sont des arguments **littéraux**.
* Compatibilité : `exec` garde sa syntaxe ; mélange possible (`exec cut … {|}sort`) ; dès
  qu'un `{|}` apparaît, lecture stricte pour toute la commande.
* (Attention : `-d" "` coupe en `-d"` et `"` en Tcl ; écrire `"-d "`.)
* Arrière-plan : question ouverte, `{|&}cut …` ou garder `exec … &`.

### 4.3 Les redirections et les destinations nommées

| Écriture | Destination |
|---|---|
| `{>}fichier`, `{>>}fichier` | un fichier (écraser, ajouter) |
| `{<}fichier`, `{<<}$texte` | l'entrée |
| `{>}@$canal` | un canal Tcl (le `>@` actuel) |
| `{>}@result` | le résultat (le défaut de stdout) |
| `{2>}@error` | une erreur Tcl de ce texte (le défaut de stderr) |
| `{2>}@result` | joint au résultat (`2>@1`) |
| `{2>}@stderr` | la sortie d'erreur de l'interpréteur, sans échec |
| `{2>}@null` | jeté |

`@result`, `@error`, `@null` ne peuvent pas être des noms de canaux (Tcl génère `file3`,
`sock5`…). En réserve : `{2>$}var` (un flux dans une variable).

**Le `tee`.** Une redirection placée dans une étape s'applique à cette étape ; si l'étape est
aussi suivie d'un `{|}`, sa sortie va aux deux. Plusieurs redirections d'un même flux le
dupliquent. Coût : Tcl s'interpose (`chan pipe`, copies `fcopy`) au lieu de relier les
descripteurs ; portable, Windows compris ; seules les étapes qui dupliquent paient.

### 4.4 Comparaison avec aujourd'hui (vérifiée)

    # Unix, avec le programme tee
    set top [exec cut "-d " -f1 access.log | sort | tee trie.txt \
             | uniq -c | sort -rn | tee top.txt]

    # portable, Tcl 9 : le tube est coupé en deux
    set trie [exec -keepnewline cut "-d " -f1 access.log | sort]
    writeFile trie.txt $trie
    set top [exec uniq -c << $trie | sort -rn]
    writeFile top.txt $top\n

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
| `{\|}prog args` | programme externe (le défaut) |
| `{\|#!tcl}cmd args` | coroutine Tcl à deux canaux |
| `{\|#!ksh}…`, `{\|#!powershell}…` | un shell, sa grammaire jusqu'au `{\|` suivant (talon, § 5 bis) |
| `{\|#!sql}…` | une base : en source, les lignes du résultat ; en puits, chaque ligne liée |
| `{\|{}host=srv1}prog args` | n'importe quelle étape, sur une autre machine |

    set bilan [{|#!sql}select ip from journaux where jour = {#!tcl}$jour \
               {|#!tcl}marquer \
               {|{}host=srv1,user=ana}geoip --pays \
               {|}sort {|}uniq -c \
               {|}sort -rn {>}bilan.txt {>}@result]

* Registre d'exécuteurs par interpréteur : nom, analyse éventuelle (talon), démarrage avec
  trois canaux, paramètres acceptés (section en syntaxe de notes, forme substituée
  `"|{}host=$machine"prog`). Les programmes externes en sont le premier membre ; l'exécution
  distante enveloppe un autre exécuteur (`ssh`, ou un interpréteur Tcl distant, `comm`).
* Une valeur Tcl n'entre dans `{|#!sql}` ou `{|#!ksh}` que par `{#!tcl}`, citée ou liée.
* Interpréteurs sûrs : refuser les exécuteurs externes, distants, de langage.

### 4.7 Vérifier le type en cours de flux

**D'abord sans nouvelle syntaxe : une étape de contrôle.**

    {|}zcat mesures.gz {|#!tcl}type check list(3).double {|}…

* `type check T` (préfixe fourni) : lit une ligne, la valide contre T, la transmet ou
  échoue. Paramètres : `{|#!tcl{}rejets=rejets.txt}type check T` (détourner les lignes
  invalides au lieu d'échouer), `{}cast` (convertir par `type cast` au lieu de valider).
* **Entre deux mondes typés** (deux étapes Tcl, une machine distante), une ligne porte le
  texte canonique (`type canonic -list`, `type parse`) : le type traverse le tube, et
  l'étape suivante reçoit des valeurs typées, pas des chaînes.
* Sucre éventuel, plus tard : un tube typé (un type sur le signe `{|…}` lui-même), qui
  insérerait cette étape tout seul.

## 4 bis. Cas 4 — `puts` : lever une ambiguïté d'arité

`puts ?-nonewline? ?canal? texte` : avec deux mots, le premier est le canal ; impossible
d'ajouter des textes. Le canal marqué lève l'ambiguïté :

    puts {>}stderr "x = " $x ", y = " $y     ;# concaténés (string cat)
    puts "a" $b "c"                          ;# plus de deux mots, sans canal : stdout

* `{>}` : annotation locale de `puts` (même signe que la sortie d'`exec`).
* `puts a b c` sans `-nonewline` est aujourd'hui `wrong # args` : rien ne casse. `puts a b`
  garde son sens (canal `a`) ; écrire `puts {>}stdout a b`.
* Règle générale possible : l'étiquette `{/chan}stderr` (arguments nommés pour les
  commandes C) ; `{>}` en est le raccourci.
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
connu (« ambiguous: write {X{}} for the type, {{}X} for a note »). `{list}` vaut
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
`{X cmd a b}` et passe par ce raccourci. Les éléments gardent leurs objets — types, notes
et annotations survivent jusqu'à la commande appelée (à vérifier pour les annotations encore
en attente).

| Écriture | Équivalent |
|---|---|
| `{^}set x 1` | `uplevel 1 [list set x 1]` |
| `{::geo}aire $c` | `namespace inscope ::geo aire $c` |
| `{->}cmd a b` | `tailcall cmd a b` |
| `{!}cmd a` | appel sans `unknown` |
| `{int}calcul a b` | `type cast int [calcul a b]` (contrat du résultat) |

À fixer : `info level 0` (le préfixe compris, comme un alias) ; les signes déjà pris ailleurs
(`{?}`) — la position est le receveur.

**Régler la résolution du nom, appel par appel : `{!}`.** Les étapes de la résolution :
espace courant ; `path` (le `namespace path`) ; `global` (`::`) ; `unknown` (le gestionnaire
de l'espace de noms) ; puis, dans le `unknown` par défaut : `load` (chargement automatique),
`exec` (programme externe, interactif), `abbrev` (préfixe unique, interactif).

    {!}cmd a b                        ;# strict : l'espace courant seulement
    {!{}path,global}cmd a b           ;# ce qui est permis, en liste positive
    {!{}load}cmd a b                  ;# strict, sauf le chargement automatique
    {!{}path=::test}cmd a b           ;# chercher dans ::test au lieu de l'espace courant
    "!{}path=$espaceDeTest,global"cmd a b    ;# la même, substituée (§ 3.7)

* La section est lue par le répartiteur : une forêt de paramètres, en syntaxe de notes —
  des noms d'étapes permises, et des valeurs (`path=…` remplace l'espace courant et son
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

    {#!bash}ls -l "$HOME" | grep {#!tcl}$motif > /tmp/sortie; echo fini
    {#!sql}select * from clients where nom = {#!tcl}$nom and age > 30

Le shebang délègue **l'analyse** : un talon C, enregistré par langage, lit la suite du
source avec sa grammaire, rend des jetons et le nombre de caractères consommés.

    typedef int (Tcl_LangParseProc)(Tcl_Interp *interp, const char *start,
            Tcl_Size numBytes, Tcl_Parse *parsePtr, Tcl_Size *consumedPtr);
    typedef int (Tcl_LangEvalProc)(Tcl_Interp *interp, Tcl_Size objc,
            Tcl_Obj *const objv[], const unsigned char *kinds);
    int Tcl_RegisterLanguage(Tcl_Interp *interp, const char *name,
            Tcl_LangParseProc *parseProc, Tcl_LangEvalProc *evalProc);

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

    switch $val {
        {<}0  {…}
        {==}0 {…}
        {>}0  {…}
    }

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

    # set var x${a}y${b}z        ;# TIP 126 : caractères 1-3 → Ob1, 5-7 → Ob2
    set {list}var x $a y $b z     ;# indice 1 → Ob1, indice 3 → Ob2
    # set c [string range $var 1 3]
    set c $var(1)                 ;# précisément [set c $a]
    # set d [string range $var 5 7]
    set d $var(3)                 ;# précisément [set d $b]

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

    type def command {{list}l, {string}s, {string}e}    ;# une somme étiquetée
    type def script  {list.command}                     ;# + chaîne par jointure (ci-dessous)

Les deux types sont intégrés (réservés : ni masqués ni redéfinis).

    after 100 [script {/l}[list set a 1] \
                      {/e}{b = $a * 10} \
                      {/s}{puts $a} \
                      {/l}[list incr compte]]

| Variante | Contenu | Exécution | Substitution |
|---|---|---|---|
| `/l` | une commande déjà construite | `Tcl_EvalObjv` sur ses mots | aucune : objets intacts, pas d'injection |
| `/s` | un morceau de script ordinaire | analysé puis évalué | à l'exécution |
| `/e` | une expression (affectation comprise) | `Tcl_ExprObj`, bytecode gardé sur l'objet | à l'exécution |

* **L'ambiguïté levée par le type** : une liste de listes est aussi une commande valide
  (`eval {{puts a} {puts b}}` appelle une commande `puts a`) ; seule la métadonnée dit
  « suite de commandes ». `TclEvalObjEx` évalue une valeur `script` commande par commande,
  sans passer par sa chaîne, avec la sémantique d'un script : le premier code autre que
  `TCL_OK` arrête (`break`, `continue`, `return` et les erreurs traversent), le résultat
  est celui de la dernière commande, `TCL_EVAL_GLOBAL` (`uplevel #0`, `after`) évalue au
  niveau global. `errorInfo` dit où : `(structured script, command 2, /s)`. Partout où
  le cœur évalue un objet (`eval`, `uplevel`, `after`, `catch`, `if`…) le script marche
  donc tel quel.
* **Les déclarations** : `{/s}{set {int}b 0}`. Dans `/l`, `[list set {int}b 0]` ne déclare
  pas : `list` est le premier receveur du mot et son annotation est lue là. Question
  ouverte : un constructeur de commande qui laisse les annotations à la commande appelée.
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
* Plus tard : `/e` rangé en **arbre canonique** (`::tcl::expr::parse`, patch 9 du lot 759) ;
  le bytecode des `/s` rangé dans l'enveloppe, à côté de la structure. Obstacle d'écosystème :
  les commandes qui stockent un script en `char *` (certains `bind`) perdent la structure.

## 6 bis. Questions de fond (à régler par la TIP 1)

1. **Déclarer les annotations d'une commande C.** La règle stricte suppose que chaque
   commande sait ce qu'elle accepte. Procédures : la signature `{{}…}p`. Commandes C : une
   table d'annotations par argument, attachée à la création de la commande. Sert au message
   (« must be ~, eq, == »), à l'introspection, à la complétion.
2. **EIAS.** L'annotation n'est pas dans la chaîne : `set a {int}5; string length $a` vaut 1.
   Ce qui survit au passage par la chaîne : rien (ni type, ni notes, ni option). Ce qui
   transporte entre deux mondes : le texte canonique (`type canonic`, `type parse`). Réponse
   à la question de la persistance du type interne. Première objection attendue du TCT.
3. **Introspection.** Les annotations d'un appel en cours (`info frame`) ; celles qu'accepte
   une procédure (`info args` ne montre que les noms) ; le texte source d'un mot annoté dans
   `info body` et `errorInfo` (montrer `{~}^a`, pas seulement `^a`).
4. **Sous-commandes.** `dict {~}keys`, `string {eq}…` : l'ensemble ou la sous-commande reçoit
   l'annotation ? Une règle pour les ensembles.
5. **Interpréteurs sûrs.** `{#!bash}` vaut `exec`, `{^}` vaut `uplevel` : registre de
   préfixes par interpréteur, avec une politique (refuser, filtrer).
6. **Coût nul sans annotation.** Garantie à écrire et à mesurer (fait pour les types, moins
   de 1 %) ; à refaire pour la règle stricte et les préfixes du premier mot.

Les points 1 et 2 d'abord : sans le 1, la règle stricte ne s'applique pas aux commandes du
cœur ; le 2 est la première objection.

## 7. Suite

1. Relecture de cette note.
2. Prototype du cas 1 : `{~}`, `{eq}`, `{==}` sur `lsearch` et `dict keys` ; l'erreur
   « unknown annotation » ; le filtrage `{{}…}p` à la liaison des procédures ; tests.
   Patchs du cœur.
3. Puis le cas 2 (`exec`) : un exemple de bout en bout en Tcl pur pour prouver la
   faisabilité — une commande `tube` qui prend les étapes en listes (sans changer le
   parseur), avec `chan pipe`, une étape `#!tcl` en coroutine, le `tee`, `@result` et
   `type check` ; puis le texte de la TIP 1.
