# REPRISE — état du prototype TIP 764 (valeurs annotées, variables typées)

*Fiche de reprise, 30 novembre 2026, version **v18l**. À joindre (avec `typeparse.zip`) au
premier message d'une conversation qui reprend le travail.*

## 1. Où en est-on

* **Mise au propre, découpage (5 décembre)** : inventaire par TIP dans `doc/INVENTAIRE.md` (lot 764
  en quatre TIP : Annotations, Types, Représentations, Procédures typées ; plus Optimisations ;
  arbre canonique dans le patch 9 du lot 759, nom `::tcl::expr::parse` gardé). Décidé à midi (§ 7 de
  l'inventaire) : l'annotation est une option portée par un objet (arité constante), une forêt de
  chemins (ensemble), option de mot ou note ; les listes la transportent ; deux enveloppes
  `Annot(Typé(V))` ; l'API C de la forêt (`Tcl_SetAnnotation`, `Tcl_LappendAnnotation`, …). **Fait**
  : `tclAnnotNotes.c` sort de `tclAnnotObj.c` (déplacement pur, outil local `split.py`),
  `tclAnnotInt.h` interne, statiques partagés renommés `TclAnnot…` ; patch `decoupage-annotations`
  (+ `-win` à la main après `windows-mingw`). Vérifié : 152 tests, fuzzers
  fzmap/fzgraph/fznest2/fzfold sans écart, valgrind sur les tests des notes. Soir :
  `tclTypeCompact.c` sort aussi (`tclAnnotObj.c` : 10 211 → 6 220 lignes), patch `decoupage-cases`
  (+ `-win`) ; `maj.sh` se relance quand l'archive en apporte une nouvelle version ; plus de patch
  pour `makefile.vc` (ligne à ajouter à la main, voir `noyau/LISEZMOI.md`). Les accesseurs de
  l'enveloppe se feront avec la séparation des enveloppes. Puis `tclTypeCompact.c` (renommé à la
  demande de l'utilisateur), `tclTypeCollections.c` et `tclTypeRegisterOps.c` : `tclAnnotObj.c`
  garde 4 115 lignes (TIP 1, avec le résolveur et `type debug`). Puis `tclTypes.c` découpé :
  `tclTypeBinary.c`, `tclTypeProc.c`, `tclTypeMap.c`, `tclTypeVectorize.c`, `tclTypeStraight.c`,
  `tclTypeExprTree.c` (`tclTypes.c` : 8 665 lignes ; en-tête interne `tclTypesLocal.h`). Puis le
  reste par notion : `tclTypeAlgebraic.c` (sommes et produits ensemble), `tclTypeFamily.c`,
  `tclTypeCmd.c`, `tclTypeCompile.c` ; `tclTypes.c` : 2 708 lignes. L'entrée des bibliothèques
  externes a rejoint `tclTypeRegisterOps.c` ; le pas sur les bits reste dans `tclTypePath.c` (voir
  l'inventaire). Le découpage complet se refait par `split/tout.sh` (outil local). Deux enveloppes,
  temps 1 fait : accès par macros (`TCL_ANNOT_V/S…`, `TYPEREF_…`, `ANNOTSTATE_…`), code machine
  identique. Temps 2 discuté et validé le 5 au soir : quatre formes (`V`, `Typé(V)`, `Annot(V)`,
  `Annot(Typé(V))`), ordre `Annot(Typé(V))`, enveloppe transparente (TIP 1, `Tcl_ObjType` V3 :
  `contentProc`, `setContentProc`). Temps 2a fait : vue logique et typé pur ; surface du changement
  réduite à six écrivains. Temps 2b fait : l'objet `typed`, `Annot(Typé(V))` (état qui répète le
  typeref), contenu d'un niveau logique. Temps 2c : procédures de liste de l'enveloppe d'annotation
  (lectures passées à l'intérieure) ; V3 de `Tcl_ObjType` (patch `enveloppe-v3`). API de la forêt
  (`tclAnnot.h`) et `testannotation` faits, `tests/annotation.test` (23 tests). Temps 2c fini le 6 à
  midi : `setContentProc` (garde l'enveloppe, valide), `TclEnvelopeSetContent`,
  `Tcl_SetAnnotatedValue`, patch `enveloppe-setcontent` ; les écritures de liste restent des calculs
  (valeur ordinaire). Après-midi du 6 : sections d'annotation `{T{ }notes}` (genre `notes` seul,
  autres noms réservés), blancs dans les notes, retrait de `{T@notes}`, `{P/f}`, `{f:}` ; règles par
  contrat ({X} lu par le receveur ; sans contrat : note, ou refus si X est un type connu, `{X{}}`
  type explicite, `{{}X}` note) ; `list` = `list<any>`. Voir l'inventaire § 7. Le 10 : le script
  structuré (types intégrés `command` et `script`, évaluation directe par `TclNREvalObjEx`, patch
  `script-structure`, chaîne par jointure ; t172, note TIP 1 § 6 quater). Le 10 au matin, conception
  (note TIP 1, § 3.8) : la grammaire de l'appel — verbe et rection, adverbe (préfixe du premier
  mot), préposition (préfixe d'un mot), substantif typé, adjectifs (notes), pronom (substitution),
  citation (`{*}`, `eval`) ; deux enveloppes, de mot et de notes ; une substitution livre le
  contenu, seule la syntaxe livre l'enveloppe de mot ; rection déclarée, refus avant l'appel ;
  `annot NOM` dans les procédures ; test de substitution mesuré à +0,2–0,6 % d'instructions (un seul
  type comparé ; arbre restauré). Écarté : l'arbre des appels (contexte implicite, cf. tclquadcode
  et les callframes). Pistes : les conjonctions `{?}` `{&&}` `{||}` (§ 5 bis). Le 10 après-midi :
  prototype de l'enveloppe de mot (patch `enveloppe-mot`, t173 ; t45, t46, t47, t48 adaptés :
  rection ouverte par `annot admit`, `set` range le contenu) ; suites du cœur sans nouvel échec,
  fuzzers identiques, valgrind propre ; coût +0,5 à 1,3 % d'instructions. Le 10 au soir : modèle
  complet, règle stricte (patch `mot-complet`) : toutes les têtes en enveloppe de mot, plus
  d'expiration sauf l'étiquette ; trois enveloppes contiguës (test d'intervalle) ; coût −0,6 à +0,4
  % ; 155 tests, suites du cœur, fuzzers, valgrind ; 14 tests adaptés. Reste : l'étiquette,
  `"…"mot`, fusion avec l'API publique `Tcl_GetAnnotationFromObj`. L'étiquette `{/v}` est aussi une
  tête de mot (patch `etiquette-mot`) ; restent inscrits comme frais : la commande `annotate` et le
  reste non lu d'un constructeur. Puis : plus d'expiration différée du tout (patch `sans-expiration`
  ; `annotate X $v` ≡ `{X}$v` ; reste l'expiration immédiate au retour typé) ; −2,4 % d'instructions
  sur les appels. Travaux pratiques : `exemples/annotations/aiguillage.tcl` (= t174) ; `annot NOM
  TABLE` (vérification par argument, comme une option) ; décidé : pas de rection par place, la
  commande vérifie et son manuel documente ; une information propre à l'appel est une tête de mot,
  une note appartient à la valeur. Le 11 : le parseur réorganisé (patch `parse-prefixes` :
  `ParsePrefixKind`, `ExpandWord`, `AnnotParenWordLength` ; boucle 454 → 251 lignes ; jetons
  identiques à l'octet ; −1,2 % d'instructions sur `info complete` des tests). Puis l'annotation
  substituée `"…"mot` (patch `annot-guillemets`, note § 3.7 : `QuotedPrefix`, jeton
  `TCL_TOKEN_ANNOT` à composantes ; relais `cherche "[annot motif]"$motif $L` ; t176 ; 9 tests du
  cœur passent à `"q"=x`). Décidé le 11 : `{!}` réservé ; les préfixes génériques se discutent un
  par un ; `{|}` (exec) puis `{#!tcl}` (étape Tcl d'un tube) ; points A3–A7 à revoir en détail. Puis
  `exec` en lecture stricte (patch `exec-strict`, note § 4.2–4.3 ; l'utilisateur : garder le nom
  `exec` pour l'instant ; `result`/`null` réservés comme noms de canal, la tête porte toute la
  syntaxe : `{>@}$canal`, `{2>@}result` ; le tee laissé pour `{|#!tcl}`) : `TclCreatePipeline`
  découpée (lecture classique ou stricte → `PipeIO`/`PipeStage` → `PipeRun`) ; erreurs de syntaxe
  sans effet de bord ; exec-23.x, t177. Puis l'arrière-plan par l'adverbe `{&}exec` (patch
  `exec-fond`, idée de l'utilisateur ; `result` refusé en arrière-plan ; le `&` final reste à
  l'ancienne syntaxe). Le shebang `{|#!tcl}` est mis de côté (trop gros : modèle synchrone A,
  coroutines B ou fils de copie C, non tranché). Revue des désagréments d'`exec` (guillemets en
  milieu de mot, ligne de commande Windows et `.bat`/`%`, statut ≠ 0, stderr, binaire, `<<` et
  `-encoding`, cwd/env, délai, glob vide → stdin). Fait : les têtes qualifiées `{{X}p}mot` (idée de
  l'utilisateur sur le wiki, § 3.9 : récursion jusqu'au noyau, paramètres en syntaxe de notes ; le
  noyau ni le texte ne doivent être des types : sommes anonymes, `{{}n}`, `{{*}T}` intacts) et
  l'encodage `{{<<}enc=X}`, `{{<<}binary}`, `{{>@}enc=X}result`, `{{>@}binary}result` (patch
  `exec-encodage`, t178). Questions restées ouvertes : `{<<}` sans paramètre prend-il `-encoding` en
  lecture stricte ? (non pour l'instant). Puis la ligne de commande Windows (patch `exec-windows`,
  note § 4.3 bis ; décidé avec l'utilisateur : une liste Tcl reste une liste, tout est échappé ;
  `{%}NOM` seul développement, batch seulement ; `cmd.exe /d /v:off` (+ `/e:ON`) ; `{"}mot` pour
  find ; `{-raw}` fragment brut ; Unix : `{"}` sans effet, `{%}`/`{-raw}` erreurs ; `{'}`/`{`}`
  écartés). Code Windows non compilé ici (l'installation d'un compilateur croisé a été bloquée par
  une vérification automatique) : à tester chez l'utilisateur (t179). Reste de la revue : statut ≠ 0
  (`{?}exec` ?), cwd/env par appel, glob vide, et le shebang `{|#!tcl}`. Le délai
  `{-timeout=2000}exec` : décidé avec l'utilisateur, une TIP à part entière (note § 4.2, questions
  consignées) ; `{&}exec` suffit à montrer l'adverbe du premier mot. Note § 1 bis « Ce que l'arité
  bloque » (panorama demandé par l'utilisateur : la motivation de la TIP ; chaque évolution de
  commande = une TIP à part, des dizaines ; `set {int}i` = `set -type int -- i` impossible).
  Sous-commandes (décidé) : l'adverbe sur le dernier mot du nom, `dict "-default=$v"get $D k0 k1`.
  Ensembles : un nom simple et ses noms composés sous le même mot (`log $m` / `log level debug`),
  piste `{--}` = « ni une sous-commande ». Puis les ensembles (patch `ensemble-simple`, décidé avec
  l'utilisateur : `list {::}index` n'est qu'une illustration, trop ancré ; démonstration sur `dict`,
  plus récent) : option `-simple`, `dict {--}k v` = `dict create`, `{--}` = « donnée, pas
  sous-commande » ; t180. Le 12, 8 h : **validé sous Windows chez l'utilisateur** (MinGW,
  msvcrt.dll) : 160 tests OK, 0 échec, t179 compris (lecture stricte, `.bat` par `cmd.exe /d /e:ON
  /v:OFF`, `{%}`, `{"}` avec find, `{-raw}`). Avant : Le 12 : t179 sous Windows (chez l'utilisateur)
  : tout passe sauf deux lignes de mon test, qui appelaient le `.bat` sans tête (lecture classique)
  ; corrigé dans t179 et exec-23.42 (patch `exec-windows-test`). Note § 0 bis (au-delà des variables
  : structures, facettes de VolɷDuctus, état des références : `var.T` fait, `*(…)` binaire, `cmd`
  seulement prédicat) et § 0 ter (les arguments exécutables : `command` fait, le verbe à nommer
  `verb`/`callable`, espèces constatées par `info cmdtype` + `lambda`, qualification, arité là où
  c'est du bytecode, `{script}`/`{expr}` en paramètres). Écarté avec l'utilisateur : la greffe à
  l'appel `{::ns}sub` (gain de lisibilité seulement ; « ce n'est pas parce que quelque chose est
  possible qu'il faut le faire »). Petits défauts vérifiés, notés comme idées hors TIP : NUL qui
  tronque un argument sans rien dire ; `|x` en dernier mot (lecture classique) ; décodage laxiste de
  la sortie (`replace`) même avec `{{>@}enc=X}result` ; `open |` sans lecture stricte (rejoint A2).
  Le 12 au matin : fossil remis au propre chez l'utilisateur (fichiers jamais ajoutés, dont quatre
  patchs d'ORDRE.txt ; faux `EXECUTABLE` laissés par le fossil de Cygwin, effacés par close/open
  --keep) ; `%X%` retiré de l'archive (reste d'une ancienne version de t179). Note § 0 ter réécrite
  avec l'utilisateur : deux espèces, le verbe et le script ; l'expression est un script restreint
  (TIP 759 : `(…)` est une commande, `apply {{x} {($x*2)}}`) et rapporte un `break` par un script
  imbriqué ; l'arbre canonique comme représentation d'une valeur `{expr}`, vectorisation à travers
  `{verb}` ; le cadre d'évaluation (`uplevel 1 [list expr $c]` perd le bytecode) ; la TIP 280 et la
  position portée par la valeur (difficulté : partage des littéraux) ; les petits langages compilés
  (motifs, gabarits) en points à voir. Le 12 à midi : les étiquettes sans barre (décidé avec
  l'utilisateur) : là où un type est attendu, une tête nue `{nom}` nomme d'abord un membre du type
  attendu (`return {ok}$r`, `set {pt}a {age}12`) ; un type global du même nom qui désigne autre
  chose que le type du membre est une erreur qui demande `{/nom}` ; une famille (`elf(n)`) n'entre
  pas en concurrence. Vérifié dans l'historique : la barre venait du cast immédiat de la v16l
  (résolution là où le mot est écrit, sans contexte : le conflit `{elf}$V`), retiré en v16m.
  `TclAnnotBareMember` remplace `TclAnnotOldLabel` ; corrigé aussi : `return {S/v}$x` dans une
  procédure `{S}` (« contradictory annotations »). t92 mis à jour. Restes notés : `{zz}5` inconnu
  dans un constructeur passe encore comme note (la règle v18h « levée le 6 déc. », `if (0 && …)`
  dans `TclAnnotSettle`) ; `set {K}v {a}5` avec un type global `a` donne « type mismatch » et non le
  message d'ambiguïté (la tête y est déjà résolue en type). Commentaires `{T@N}` remis à la forme
  des sections `{T{ }N}` ; code mort `atNotes` retiré de `TclAnnotSettle`. Les `ANNOTATIONS.*.md` et
  les `MANUAL.*.md` traduits décrivent encore `{T@notes}` et l'ancienne règle des étiquettes. Le 12
  après-midi, conception (note TIP 1 § 3.9, § 3.6, § 4) : les paramètres d'une préposition prennent
  la forme d'une famille, `{<<(enc=utf-8)}`, `{|(&)}`, `{|(quote=cmd)}`, `{!(path,global)}` (idée de
  l'utilisateur ; la place dans l'appel donne le sens, comme `set Nom Nom`) ; ils ne sont pas des
  notes (les notes restent une forêt qui voyage). Écarté : `{{X}p}` (doubles accolades, couches,
  collision `{{int}a}` = produit anonyme). Le prototype lit encore `{{<<}enc=…}` : à migrer. Les
  représentations : décoration du type, `list(soa)`, `list($n,aosoa(512)).point`, noms réservés
  (sinon type préfixe), égales au type nu (TIP 3). Historique vérifié : la zone blanche `{T{ }n}`
  venait de la collision `{{int}color=red}` (champ de produit, 6 décembre) ; les genres de sections
  (`repr`, `opt`, `trace`, `to`, extensions) sont restés sur le papier, le parseur n'accepte que
  `notes`. Question laissée ouverte : la forme des notes avec un type (`{K{ }u=kg}`, ou
  `{{K}a;{note}u=kg}` avec des genres réservés). Fait le 12 après-midi : la forme famille des têtes
  qualifiées (`tclAnnotObj.c` : `HeadParen` ; noyau = un signe ; l'ancienne forme refusée avec la
  nouvelle dans le message ; patch noyau `tetes-famille` : commentaires de `tclPipe.c`/`tclIOCmd.c`,
  exec-23.25–23.36 réécrits, exec-23.47) ; t178 réécrit (plus une famille de types et un type
  préfixe, inchangés). Puis (17 h 50, avec l'utilisateur) : la règle du « signe » retirée (une tête
  n'est jamais à la fois préposition et type ; le noyau peut être un mot, `{eq(nocase)}`) ; à la
  création du mot, `QualifiedHead` exclut aussi les familles déclarées (`TclTypeIsFamilyName`,
  `tclTypes.c`) : `elf(2)` reste un type. Le 13 au matin (décidé avec l'utilisateur) : les notes
  entre parenthèses, `{{T}(forêt)}mot`, `{(forêt)}mot`, `{{X}()}` le type explicite ; retirées avec
  la nouvelle écriture dans le message : `{T{ }n}`, `{T{notes}n}`, `{{ }n}`, `{{}n}`, `{X{}}`, les
  notes lisibles `{b=1}` ; un nom inconnu sous contrat est une erreur (`unknown type`) ; `{x:}`
  donne « is now written {/x} ». Notes d'instrument : racines `@` en arbre
  (`{(@capteur.(trace,step))}`), le crochet reçoit chaque feuille, la feuille dit l'instrument,
  `type debug when` vaut pour la branche ; `{@nom}` reste l'abréviation. `TclAnnotSections` rend la
  place de la tête (`headStart`) ; `type canonic` écrit `{{mm}(ok)}5`, `-type -notes` `{mm}(ok)`.
  Corrigé en passant : `type parse` d'un élément noté dont le contenu est mal typé libérait une
  valeur deux fois (plantage ; existait avant). Patch noyau `notes-foret` (message de `tclVar.c`).
  Tests : t181 (nouveau), 21 sorties réécrites (notation) ; exemples aiguillage, null. Puis les .md
  repris avec les nouvelles formes : MANUEL (exemples de notes, `list` et les notes), 764.md
  (écriture des notes, forme canonique, notes d'instrument en arbre), ANNOTATIONS.fr/en (§ 2.0 point
  du 13 décembre, exemples des § 2.1, 2.3, 2.6, 3, 3.1, 6.3b ; étiquettes sans barre ; familles
  locales `/nom`), avis en tête des traductions v13 (de, es, it, nl, pt) ; laissés tels quels : les
  journaux (REPRISE, noyau/LISEZMOI, INVENTAIRE) et les PISTES, qui racontent l'histoire. Le 13, une
  donnée ou un appel (décidé avec l'utilisateur ; son analyse : `list` construit des données et des
  appels) : `list`/`lappend` sans type restent ambivalents ; une valeur rangée est une donnée
  (`set`, liste typée, `lappend`/`lset`/`linsert`/`lreplace` sur elle) : préposition refusée
  (`TclAnnotCheckDataWord`), nom inconnu refusé (`TCLA_SETTLE_DATA` dans `TclAnnotSettle`), notes
  `{(…)}` gardées ; la commande `call` (valeur `command/l` qui garde ses têtes, rection vérifiée dès
  la construction si le verbe existe — « mille fois oui ») ; une valeur `command` s'évalue sans sa
  chaîne et sa chaîne garde les têtes ; patch `donnee-appel` ; t182 ; t47, t173, t174 (et l'exemple
  aiguillage) mis à jour. Essai écarté le matin même : une rection « types » pour `list` (elle
  cassait la construction d'appels). Reste noté : `string range` d'une valeur `command` lit le
  contenu, pas le texte avec les têtes (comme tout script structuré). Puis (remarque de
  l'utilisateur : `linsert` sert à fabriquer des appels) : `linsert`, `lappend`, `lreplace`, `lset`
  sur une valeur `command/l` gardent les têtes et vérifient la rection du verbe
  (`TclAnnotCheckCallRection`) ; t182 complété. Puis (décidé avec l'utilisateur) : corrigé le défaut
  ancien, `lappend` dans une variable sous contrat `command` (une somme) perdait la variante (« fits
  variants l, s and e ») : un appel en forme de liste complété garde sa variante
  (`TclAnnotSetContent`, et `TclTypedVarPrepareWrite` / `Tcl_LappendObjCmd` sous contrat) ; et les
  commandes de liste lisent une tête de type sur leur argument liste (`linsert {command}$L …`,
  `lreplace`) ou leur nom de variable (`lappend {command}cmd …`, `lset {list.int}v …`) : travail
  dans ce type, résultat qui le garde ; sur un nom, la tête déclare comme `set {T}nom`. `{command}`
  : une liste ordinaire devient `/l`, un appel garde sa variante si son contenu est une liste
  (décidé par le type du contenu, pas par le nom), `/s` et `/e` refusés (« a list command works on a
  command in list form »), `{command/l}` accepté. `TclListCmdTyped`, `TclListArgTyped`,
  `TclListVarTyped`, `TclCommandListForm` (`tclAnnotObj.c`) ; patch `tete-liste` (`tclCmdIL.c`,
  `tclVar.c`) ; corrigé en passant : le cas « un élément en fin » de `linsert` perdait les têtes
  d'un appel sans vérifier la rection. t182 complété. Reste noté : `lappend {T}x` sous un autre
  contrat redéclare comme `set` (l'erreur vient de la valeur qui n'entre pas). Puis (décidé avec
  l'utilisateur) : l'expression en arbre, le type réservé `expr` (somme étiquetée par un premier
  membre littéral `kind` : `n`, `pre`, `call`, `tuple`, `seq`, `var`, `word`, `lit`, `str`, `cmd`,
  `sub` ; un texte devient un arbre à la validation, `TclExprTreeNormalize` ; la chaîne est le
  source, `TclExprTreeText` ; le cœur lit le source, `expr $E`) ; les sauts `<left>`, `<right>`,
  `<items.k>` (deux arêtes qui ne diffèrent que par la variante : pas transparent) ; les prédicats
  de chemin `((…))` après `<**>`/`<*>` (`.membre`, `$` le nœud, membre absent = non retenu ; `.`
  préféré à `/` par l'utilisateur) et l'écriture à travers eux dans tous les nœuds retenus
  (`PredWrite`). Puis le type constant `{"n"}` (choix de l'utilisateur ; `BuildGroup` de
  `tclTypeParse.c` accepte une valeur comme type d'un champ ; un champ constant omis prend sa valeur
  ; message « is not "n" (a constant) ») : la définition d'`expr` n'a plus de types auxiliaires
  `kind_*`. Puis `command/e` relié au type `expr` (`{expr}e` dans `command`, `expr` défini avant ;
  `TclTypedEvalScript` évalue le source par `TclExprSourceCached`,
  `TclTypedCommandText`/`TclTypedScriptText` écrivent le source, `TclTypedCommandKind` ;
  `TclTypedConformHint` laisse un texte entrer dans une variante `expr`) ; t172 : « fits variants l
  and s » (un texte nu n'est plus un arbre). Retour de l'utilisateur (tests.sh sous Windows,
  livraison précédente) : t32 (sortie `.tcl.out`, que ma boucle de vérification ne comparait pas :
  corrigée) attendait « matches no variant of mgc » ; message d'un type constant nommé : « is not
  "MAGI" (the constant type mgc) » ; t9 et t17 (sans sortie, code de retour) écrivaient `set S
  {string}{…}`, refusé comme ambigu depuis les règles du 6 décembre : réécrits `{{string}()}`,
  `{{list}()}`. Puis les mots source (décidé avec l'utilisateur) : le type réservé `words` (liste de
  textes source de mots) et la variante `command/words` ; `{/words}{texte}` lit une commande
  (`TclWordsOfText`) ; la chaîne est la commande jointe, l'évaluation celle d'un script (bytecode
  dans l'anneau, `TclSourceCached`) ; un argument de `lappend`/`linsert`/`lreplace`/`lset` est un
  mot-valeur protégé, `{words}X` le source (`TclWordsSourceOf`, dans
  `TclAnnotListReplace`/`TclAnnotListSetElement`) ; le membre `script` d'un `cmd` d'`expr` est
  `words` ; `[a; b]` reste `str`. Règle de lecture : un texte (qui a une chaîne) se relit en
  commande, une liste sans chaîne est déjà des mots. t184 ; t172 : « fits variants l, words and s ».
  Puis (point 4, avec l'utilisateur) : un `/s` se lit en mots par les commandes de liste
  (`AnnotListView` → `TclAnnotWordsView`, table par objet libérée avec lui), une modification le
  rend `command/words` (`TclAnnotSetContent`, `TclCommandSToWords`, `ListFormType`) ;
  `TclCommandListForm` refuse `/e` et un `/s` de plusieurs commandes, appelé aussi par
  `TclAnnotListReplace`/`TclAnnotListSetElement`. Écarté en route : traiter une liste sans texte
  comme des valeurs à protéger dans la normalisation de `words` (les listes internes, chemins
  d'`expr`, en passent) ; la protection se fait là où une liste de valeurs entre sous
  `{command/words}` (`TclListArgTyped`). t182 (trois sorties : le refus devient la lecture en mots),
  t184 complété. Puis deux restes corrigés (avec l'utilisateur ; 1 et 2, le bytecode gardé et la
  rection d'un `/words` à la construction, sont des optimisations ; 3, la lecture d'un `words`, à
  voir à l'usage) : un prédicat de chemin a sa syntaxe vérifiée à la compilation du chemin
  (`PredCheck` : membres et `$` remplacés par "") ; un appel, un script, une expression se lisent en
  texte par leur chaîne, têtes comprises (`AnnotContentProc`, `TCL_CONTENT_STRING`/`CACHE`) :
  `string range` et `string length` ne perdent plus les têtes. t183, t184. Puis le point du verbe,
  décidé avec l'utilisateur (note § 0 ter) : le nom `verb` (pas `callable` ni `cmd`) ; un préfixe de
  commande, au sens du wiki ; la TIP 284 (`invoke`) en regard ; `{verb(signature, retour)}`, la
  signature en produit (liste typée d'une procédure typée) ou en liste (arguments d'un `proc`), le
  retour optionnel ; espèce constatée (`info cmdtype`, `lambda`) ; vérification à l'entrée selon
  l'espèce, un type qui n'entre pas refusé, un retour non typé vérifié au retour ; coroutine :
  existence seulement (`yieldto` reprend avec n arguments). Étape 1 faite : le type réservé `verb`
  (somme `{list}proc, native, alias, ensemble, coroutine, object, import, lambda, unresolved`),
  `TclVerbNormalize` (existence, qualification, espèce, restriction), appelé par `TclTypeComplete`,
  `BuildSum` (set {verb}, étiquettes, contrats de variante) et `TclAnnotSetContent` (un verbe
  complété ou changé est relu) ; l'espace de noms d'un paramètre est celui de l'appelant
  (`TclTypedProcBind` le pose, `VerbNamespace`). Choix (b) fait sans réponse explicite : un nom
  pleinement qualifié introuvable est accepté (`verb/unresolved`). t185. Étape 2 faite :
  `verb(signature, retour)`, `verb` devenu une famille (`type def {::verb({string}sig = {},
  {string}ret = {})}`, `TclTypeIsVerb` par la famille ; une instance sans paramètres s'affiche
  `verb`, `tclTypeGeneric.c`) ; `TclVerbCheckSignature` (procédure typée ou non, lambda, alias suivi
  ; une commande C, un ensemble, une coroutine attendent l'appel) ; un type qui n'entre pas est
  refusé sauf `type convert` ; un verbe complété perd sa signature (sinon `lsort -command` échouait,
  et un plantage suivait) et garde son espèce sans recherche si son premier mot n'a pas changé. t185
  complété. Étape 3 faite (choix A de l'utilisateur) : le contrat dans le préfixe,
  `::tcl::verb::call SIGNATURE RETOUR PRÉFIXE ?arg…?` (`TclVerbCallObjCmd` : arité de la signature,
  arguments conformés, `Tcl_EvalObjv` sans cadre, retour conformé) ; posé par `TclVerbNormalize`
  quand `VPNeedsCall` (retour attendu non déclaré, argument typé que la cible ne type pas, cible
  inconnue) ; un préfixe sous contrat relu est déroulé puis réenveloppé. t185 (lsort, `{*}`, after,
  trace). Noté pour une TIP « C » (inventaire) : l'export d'un verbe et `cproc`. Reste : le type des
  mots du préfixe, la sous-commande d'un ensemble, `lappend` sur un verbe sous contrat (l'argument
  va après le préfixe intérieur, donc compte pour la signature). Puis (question de l'utilisateur sur
  la rection) : `::tcl::verb::call` refusait toute tête (« accepts none ») ; il est maintenant
  transparent (dans les receveurs `any`), un mot qui porte une tête passe sans conversion et c'est
  la rection de la cible qui le lit, à l'appel. Reste : `call {*}$f …` sur un verbe sous contrat
  vérifie la rection du contrat, pas celle de la cible ; une signature qui déclarerait une rection
  (notée dans la note : `verb(signature, retour, rection)`, pour plus tard). Puis les facilités des
  signatures typées (décidé avec l'utilisateur) : la comparaison réécrite (`VerbParams` : fixes
  avant, groupe variadique, fixes après ; `VPAssign` selon TIP 288 ; `VPMatch` essaie les nombres
  que la signature peut donner) ; variadique n'importe où et répétitions d'un produit, liens
  `{var.T}` des deux côtés, défauts dans la signature attendue, options refusées dans la signature,
  `--` ajouté après les options du préfixe d'une procédure typée à options (`ProcOptWalk` ; les mots
  d'option du préfixe ne comptent plus comme positionnels), retour déplié compté comme non déclaré ;
  le contrat rend des valeurs typées (`TclTypedConform` rend le contenu : `TclNewAnnotated`). t185
  complété. Puis (14 décembre, points 1 à 3 du verbe) : `VPCheckPrefix` (les mots du préfixe contre
  leurs paramètres, rangés typés), `EnsembleTarget` (sous-commande : liste, table, commandes
  exportées ; suivie), `TclVerbCheckSignature` réécrit sur une liste de mots qui suit alias et
  ensembles ; un verbe d'une autre signature entre dans un contrat `verb` en étant relu
  (`ImplicitTo`) ; corrigé le déroulé d'un préfixe sous contrat (`TCL_INDEX_END + 1` ne voulait pas
  dire « à la fin ») ; le point 3 n'était pas un défaut : compléter un verbe sous contrat est une
  application partielle. t185 complété. Pas de patch du cœur ; t183 ; t154 : le message « name the
  edge » sans l'exemple `<fils.0>`. Puis (14 décembre, points 4 et 9, avec l'utilisateur) : un texte
  donné à `{script}` devient un script, commande par commande, chacune un `command/words`
  (`TclScriptOfText` par `Tcl_ParseCommand`, commentaires sautés ; `TclExprTreeNormalize`, et
  `BuildValue` pour `set {script}s TEXTE`) ; une valeur `expr` évaluée comme un script est
  l'expression (`eval $e`, `uplevel 1 $c`, bytecode gardé ; patch `expr-eval`, une ligne de
  `TclEvalObjEx`) ; un script dont aucune commande n'est `/l` s'évalue par son texte joint, gardé
  compilé (`TclSourceCached`) : `proc tantque {{expr}c; {script}corps}` s'écrit avec `uplevel 1 $c`
  sans `[list expr …]`. t186. Puis (mesures et diagnostic demandés par l'utilisateur) : ce premier
  jet était plus lent que le Tcl habituel (texte recomposé à chaque évaluation, ×1,4 à ×2,6 en
  instructions), faussait les lignes d'`errorInfo`, perdait `info frame` et refusait `yield`.
  Corrigé par l'idée de l'utilisateur, le nœud (Type, (Valeur, Source)) : `tclSourcedObjType`,
  `TCL_ANNOT_V` le traverse, `TCL_ANNOT_SLOT` pour les détenteurs ; `TclTypedSetSource` (le littéral
  de l'appelant, dans `DeclareField` et `set {T}x TEXTE`), `TclTypedSourceOf`, `TclTypedPeekSource`
  ; nœud valide tant que la valeur a sa chaîne ; `EvalSource` : `TclArgumentGet` puis
  `TclNREvalObjEx`, ou `Tcl_NRExprObj`. Écartée : la table annexe. Mesures par tour : condition 7
  040 → 5 820 (habituel 7 040), corps 3 170 → 3 730, trois commandes 6 000 → 6 570 ; traversée du
  nœud +0,15 % sur les fuzzers. t183 : la chaîne d'une expression est son texte d'origine. t186
  complété (chaîne, ligne, `info frame`, `yield`, écriture, copie). Puis (demande de l'utilisateur)
  : les 560 instructions restantes retirées et l'anneau supprimé. Patch `eval-un-test` :
  `TclNREvalObjEx` remplace un script sourcé par sa source (`TclTypedScriptSource`, en ligne) et
  continue ; sinon `TclTypedEvalObj` (en ligne : nœud d'expression → `TclTypedEvalSource` ;
  `TclTypedEvalSlow`, un seul `TclAnnotInfo`) ; `TclArgumentGet` cherche sur la source. Deux types
  de nœud (`tclSourcedObjTypes[2]`, script et expression). `AnnotContentProc` et les commandes
  `/words`, `/e` d'un script mixte lisent la source du nœud. Mesures par tour : condition 7 057 → 5
  435 (habituel 7 057), corps 3 170 → 3 244, trois commandes 6 004 → 6 086, dont 29 pour la lecture
  de `{int}n` ; le relais lui-même : environ 30. t186 : deux sites, `string range`, `expr $e`. Puis
  (accord de l'utilisateur) : un script `/l` sans pile C — `TclTypedEvalScript` pose un état
  `ScriptRun` et une chaîne de rappels (`ScriptStep`, `ScriptNext`) : `/l` par `TclNREvalObjv` sur
  une copie privée des mots, `/words` par `TclNREvalObjEx` sur sa source, `/e` par `Tcl_NRExprObj`
  (au niveau global : `::expr` sur la source par `TclNREvalObjv`) ; pas de patch du cœur. t186 :
  `yield` au milieu d'un script `/l`, erreur, `break`, global, récursion de 20 000 niveaux ;
  coroutine détruite en suspens sans fuite. Puis (demande de l'utilisateur) : brouillon de TIP pour
  cette partie, `doc/TIP-code.md` (en anglais, sur le modèle de `doc/764.md`, « Requires: 764 ») :
  types réservés `command`, `script`, `expr`, `words`, `verb`, `call`, évaluation (nœud Source, TIP
  280, NR), structures de contrôle maison, les trois patchs du cœur, alternatives écartées, points
  ouverts. MANUEL : la chaîne d'une expression écrite est son texte. Puis (décidé avec
  l'utilisateur) : la série des TIP renumérotée dans `doc/INVENTAIRE.md` § 1 : 1 Annotations, 2
  Types et chemins, 3 Procédures typées, 4 Débogage (+ proto-types), 5 Représentations (compactes et
  binaires), 6 Vectorisation (+ ligne droite), 7 Code comme valeur typée, 8 C (cproc, ffi, export
  des verbes, `type c export`, `abi`) ; la 764 actuelle se scinde en 1 et 2. Puis, discussion (TIP
  1, niveau générique) : signification globale / traitement local (un registre des significations
  par interpréteur, `{~}`, `{eq}`, `{==}`, auquel une commande adhère par sa rection) ; les préfixes
  du premier mot restent locaux ; `{|<}` (lire et vider la variable) comme démonstrateur d'un
  préfixe du parseur — ces trois points à confirmer avant de les écrire. La composition (`{.}`, la
  fusion producteur–consommateur, `{µ}` écarté) : en note seulement, `doc/PISTES-composition.md`, à
  reprendre au moment des optimisations. Puis (accord de l'utilisateur) : `doc/TIP1-cas.md` § 2 bis,
  « Signification globale, traitement local » : trois sortes de têtes ; une signification est un
  type d'objet (l'annotation choisit le `Tcl_ObjType` pour l'appel, ce qui reste est un cache : le
  shimmering maîtrisé) ; le registre par interpréteur, l'adhésion par la rection ; première vague :
  motifs (`~`, `glob`, `eq`, `==`) et sources (`<`, `<@`, `<<`) ; `{^}` (`levelReference`) ; le
  recensement des types d'objets du cœur ; la frontière avec les types (« une annotation choisit une
  lecture pour un appel ; un type est une lecture qui dure »). Table de réservation mise à jour.
  Puis (accord de l'utilisateur) : prototypes. `{|<}` (« met la référence à 0 ») : `PREFIX_MOVE`,
  `TCL_TOKEN_MOVE`, `::tcl::move`, `TclMoveVar` ; patch `deplacer`. Le registre des significations :
  `annot meaning`, `annot match`, `TclMeaningMatch`, `TclPatternSigns`, messages de rection nommés,
  désactivation par le maître ; adhérents `lsearch` (`{glob}`), `switch` (par branche), `uplevel`
  (`{^}`, `{--}`) ; patch `significations`. t187 ; sorties de t173, t174, t176, t177, t182, t185
  (messages : « must be ~, glob, eq or == », « annotation {~} (regular expression) is not accepted
  by »). Rapport avec `Tcl_BounceRefCount` noté (même sujet, sens inverse). Puis (idée de
  l'utilisateur) : `puts {<}$f`, `puts {<@}$c`, `puts {<<}$t` (deuxième adhérent des sources,
  `{<(enc=E)}`) ; patch `puts-sources` ; t187 complété. Puis `puts {>}$dest {<}$f1 {<}$f2` (décidé
  avec l'utilisateur : destination n'importe où, saut de ligne selon `puts`, `{-no}` à voir) :
  `PutsAnnotated`, famille « destination » au registre ; patch `puts-destinations`. Puis : on ne lit
  pas un sens dans la représentation interne (l'annotation la choisit, elle ne se lit pas à rebours)
  ; le message de `puts` indique la correction ; patch `puts-message`. Puis (17 décembre, décidé
  avec l'utilisateur) : plan en cinq étapes — 1. `annot` → `mark` ; 2. déclarations
  `{{T}(marques)}nom`, `{(marques)}nom`, adverbes sur le nom de la procédure ; 3. `args` garde les
  marques qu'il déclare, `list` les refuse ; 4. `dict` variadique (`keys.(…)`, `values.(…)`) ; 5.
  arbre des marques, `%` = glob partout (`exec` : expansion des noms de fichiers), `{%%}NOM` pour la
  variable de `cmd`. L'idée des chemins en constructeur (`{/cell.data}`, garde-fou sur une note qui
  porte le nom d'un champ) : en note seulement, `doc/PISTES-constructeur.md` (TIP 2). Étape 1 faite
  : commande `mark` (`get`, `params`, `match`, `meaning`, `admit`, sans argument : l'adverbe) ;
  t188. Restes : bytecode d'une valeur `expr` dans un anneau par fil. Une liste typée modifiée par
  `linsert`/`lreplace`/`lappend` hors contrat redevient une liste ordinaire. Suite : le portage sur
  9.1 + lot 759 et l'écriture des TIP. Piste notée : variables typées « déballées » (cases entières
  et doubles par cadre d'appel, sans `Tcl_Obj`), TIP des optimisations, après les enveloppes.
* **Conception (21 novembre)** : `doc/CONCEPTION-facettes.md`. Des sortes d'objets déclarées par les
  types : `meta.class` (une sorte = un produit de facettes : Entity, Relation, Convolution),
  `Facet(D)` générique (`carry`, `inherit`, `life`), `Lifecycle` (les six étapes de TclOO : name,
  alloc, construct, clone, reclass, destroy), liens vers les objets avec écriture par chemin, sortes
  Être, Entité, Relation (`relatif`), Convolution (`actif`, `conséquences`) ; facettes propriétés,
  références, convoluences, def (`dialect(oo::define)`) ; les états se déduisent des conséquences.
  Remplace le modèle de la TIP 558. Réserves consignées au § 12 (profondeur et messages, `set`
  créateur, intégrité des liens, générique/spécifique, coût). Premier prototype (21/11) dans
  VolɷDuctus : `moteur/facets.tcl` (sortes `Being`, `Entity` ; noms du code en anglais), références
  et convoluences dérivées, promesses exhaustives, fermeture. Puis `Relation` et `Convolution`
  (facettes `beings`, `actants`, `situations`, `consequences`) : relations et verbes du `.vdm` en
  deviennent des classes. Accès par chemin en Tcl (`facets::get/put`, `!m`, `!m|chemin`), le langage
  des futurs `$obj(chemin)`. À reporter dans la spécification quand le C viendra : `{*}Parent` pour
  l'héritage des produits (parenté seulement pour les `meta.`), chemins à travers les objets
  (`$l(beings.contenu.nom)`), `!m` qui rend un nom de commande, `|` qui appelle (chemins littéraux
  seulement), commentaires `#` dans les définitions. Ensuite : brancher le suivi sur ces objets,
  méthodes publiques tirées des convoluences.
* **v18m, ligne droite : collections typées en objets** (4 décembre ; l'utilisateur : « toute
  collection typée, même si pas en case, ça serait une bonne chose » — la procédure reste typée).
  `SLInputOf` : la disposition en cases si le type le permet (`lay`, sinon NULL), et toujours le
  chemin en rangs (`npix/pix` : rang d'une liste, position d'un champ ; la feuille un `double`) ;
  `SLReadObj` à l'appel quand la valeur n'est pas dans ses cases : contenu par contenu
  (`TCL_ANNOT_CONTENT`), liste ordinaire par `Tcl_ListObjGetElements`, un dernier niveau en cases de
  scalaires lu dans sa case, la feuille par `MNumOf` (double seulement). Résultat : `cells` si le
  retour est une liste de longueur fixe en cases de flottants (`TclCompactNewDoubles`), sinon toute
  collection de forme fixe (liste de longueur fixe ou produit) : la forme du tuple gardée par
  `SLMatch` (`shape` : -n un tuple, k la feuille k), `SLBuild` en listes de doubles, puis
  `TclTypedProcReturn` (le même retour typé que le corps ordinaire ; un échec rend la main au corps,
  l'état de l'interpréteur rendu). Mesures (meilleur de 5) : 3×3 en objets 5,06 → 3,24 µs, cases ×
  objets 5,80 → 3,11, en cases 6,42 → 1,59, milieu d'un segment (produit rendu) 1,68 → 1,05. Le
  reste en objets : le retour typé par le texte (`TclAnnotCastText`) — à faire directement
  (perspective). t159 : cinq procédures (objets × objets, cases × objets, produits en objets,
  produit rendu, liste de longueur libre ; liste trop courte, entiers dans une liste double), 200
  paires en objets. Fuzz `fzsl3.tcl` (local : fzsl2 sans `{-compact}`) : 0 écart. Vérifié : 142
  tests ; t159 sans ÉCART dans 5 réglages ; valgrind (t159, fzsl3).
* **v18m, ligne droite : affectation par tuples** (4 décembre ; l'utilisateur propose
  `((a,b,c),(d,e,f),(g,h,i))=$m` puis le tuple : plus court, surtout plus lisible, « les variables
  intermédiaires ne sont que pour le confort d'écriture… dans le reste du corps, elles ne sont que
  lues » ; « le 1, oui. Les 2 et 3 non, gardons une petite primeur pour TIP764 » — pas d'entrées en
  listes ordinaires, pas de ligne droite pour les procédures non typées). Constat d'abord : dans
  l'arbre, une commande-expression n'est reconnue que si elle est tout le corps (ou tout le
  départ/pas d'un `for`) ; trois commandes `(…)=$m` à la suite donnent « invalid command name » ; il
  faut `( MOTIF = $m ; MOTIF = $M ; TUPLE )`. Fait : `SLSplitSemi` (les `;` de premier niveau),
  `SLAssign` (`MOTIF = $param`, param typé), `SLPattern` (le motif contre le type du paramètre :
  listes de longueur fixe par rang, produits par nom de champ ; un nom par feuille flottante → alias
  `alName/alPath/alArg` dans `SLProg`, ni paramètre ni doublon), `SLLeafAdd` lit `$a` par l'alias
  (`SLInputOf` avec le chemin). Diagnostic `straight` : « this statement is not a tuple assignment
  PATTERN = $param of a parameter in cells » avec la partie. Compté : 245 caractères hors blancs
  contre 457 pour `matmul@ari`. Mesures : 7,0 → 1,55 µs (matmul@ari 1,45). **Fuite ancienne
  trouvée** (valgrind, aussi dans la v18m du matin) : `TupleIndex` (affectation par tuples
  ordinaire) ne libérait pas les niveaux intermédiaires quand le contenu est en cases (une ligne de
  matrice est un objet neuf) : 900 blocs perdus pour 100 appels ; corrigé (chaque niveau tenu, le
  résultat rendu avec une référence ; les appelants ajustés). t159 : six procédures (produit par
  tuples, produits x/y, noms et chemins mêlés ; refus : motif d'une autre forme, nom qui est un
  paramètre, affectation scalaire), 200 paires au hasard comparées à `TCL_TYPE_NOSTRAIGHT` et à
  `matmul@ari`. Vérifié : 142 tests ; t159 sans ÉCART dans 5 réglages ; fzsl2 : 0 écart ; valgrind.
* **v18m, vectorisation, point 3 : boucles imbriquées** (4 décembre, « allons pour le point 3 »).
  Visé : le produit de matrices `lmap ra $A {lmap cb $T {set s 0.0; foreach x $ra y $cb {set s [expr
  {$s + $x*$y}]}; set s}}` (n² plis intérieurs, chacun payant le coût fixe d'un appel). Fait
  (tclTypes.c seul) : **`VecDxRun`** (le programme flottant / par blocs de la voie complexe sorti en
  fonction, tampons `VecDxWork` alloués une fois) ; **voie `nest`** (`VecNestLoop`, enregistrée
  avant typemap, lmap seulement) : `VecNestParse` (Tcl_ParseCommand : `set s NOMBRE|$v`…, un
  `foreach v1 $L1 ?v2 $L2…? {corps}` dont le corps passe `TclVecCompilable`, puis `set s`, s une
  variable de départ), forme gardée dans la case du corps (`VecSlot.nest`, tenue pendant l'appel :
  `refs`/`dead`, car `VecScriptGet` du corps intérieur peut reprendre la même case et la libérer en
  cours — panne trouvée par le fuzz) ; `VecNestRun` : entrée de la voie complexe du corps intérieur
  (`dxOK`, sans chemin), noms classés (variable intérieure → colonne, départ, valeur fixe double),
  écrits seulement parmi les départs ; lignes de la liste extérieure (`NestRow` : cases par
  `TclCompactScalarInfo`/`VecCellNum`, sinon éléments `MNumOf` + forme canonique si `asIs`) en un
  tableau n × m, listes fixes une fois ; un `VecDxRun` par ligne ; puis variables comme après la
  boucle ordinaire (extérieure = dernière ligne, intérieures = dernier élément, départs = dernière
  valeur), résultat liste de doubles. Le nom de la variable extérieure est copié (le littéral de la
  liste des noms change de forme à la recherche de la variable et libérait l'élément — trouvé par
  valgrind). `TclVecCompilable(isLmap)` accepte la forme (`VecNestForm`). Seuil `NEST_MIN` 32
  éléments, puis 12 (l'utilisateur : « Oui tu peux fixer le seuil à 12 ») : mesuré avec le seuil à
  1, 3×3 9,9 µs ordinaire / 10,0 imbriqué, 4×4 21,1 / 8,7 ; t162 reçoit trois cas (4×4 translation ∘
  rotation, 4×4 appliquée à un point, 3×3 sous le seuil). Perspective notée : une matrice appliquée
  à beaucoup de points (`lmap p $points {lmap row $M {…}}`) appelle la voie imbriquée une fois par
  point ; le troisième niveau d'un trait la ferait en une passe. `TCL_TYPE_NONEST`. Mesures
  (meilleur de 5, processus séparés) : n = 8 : 121 µs ordinaire / 127 chaque pli seul / 27 imbriqué
  ; 16 : 692 / 521 / 82 ; 32 : 4 480 / 2 124 / 324 ; 64 : 31 852 / 9 484 / 1 764. **Défaut ancien
  trouvé** (depuis la v18l) : la liste des collectes du profil (`collects`) et la liste `expr`
  étaient testées par `->length` (la longueur du texte, 0 pour une liste sans texte) : un `foreach j
  [lseq 32] {lappend r [expr …]}` passait pour vectorisable et laissait `r` vide (la v18m du matin
  rend `""`), et avec le `for` compté, `for … {lappend r …}` aussi (trouvé par le banc : la matrice
  `mat 32` vide). Corrigé (`VecListLen`). t162_imbriquees (nouveau) : formes (produit, ligne ×
  transposée, normes, deux cumuls, départ par variable et valeur fixe, matrices en cases, `s = $x`),
  refus (entiers, départ entier, longueurs diverses, division par zéro, trace, ligne lue comme
  nombre), régression lappend ; trois réglages (défaut, NONEST, NOVECLOOP). Fuzz `fznest.tcl` (local
  : 7 × 300, ~48 % imbriquées, matrices en cases un tiers du temps) : 0 écart ; fzscript, fzscript3,
  fzfor : 0 écart. 142 tests ; modes (OPS=off : 0 écart contre la référence) ; nouveaux tests sans
  ÉCART dans 7 réglages ; tests du cœur lmap, foreach, for, compile, interp : 723, 0 échec ;
  valgrind. Pas encore : `foreach` extérieur qui collecte par `lappend` (mm_naif), `for` imbriqués,
  la boucle à trois niveaux d'un trait.
* **v18m, `for` compté : formes TIP 759 et limites** (3 décembre ; l'utilisateur : « N'oublie pas
  qu'avec TIP 759, on peut écrire l'initialisation et le pas comme des expressions »). Formes
  acceptées par l'arbre (vérifié) : départ `(i = A)`, pas `(i = $i + K)` ; `+=`, `++` n'existent pas
  (la page wiki de la TIP 759 ne montre que `=`). `VecForParse` lit aussi le pas `(i = $i + K)`, `(i
  = $i - K)`, `(i = K + $i)` (espaces libres, K entier écrit), `TclVecForCompilable` le départ `(i =
  ENTIER)` pour le nombre de tours connu. **Panne trouvée** en lisant un script par l'entrée
  standard (les procédures d'`auto_load` compilent `for {} …`) : la seconde lecture du départ
  repartait d'un pointeur laissé à NULL par la première ; corrigé (repart de `start`), cas `for {}`
  ajouté au test. **Limites de l'interpréteur** (tests complets du cœur : interp-34.2, `interp limit
  command` sur un `for` dont le corps est `expr {1+2+3}`) : la boucle vectorisée se faisait en une
  commande et passait la limite ; c'était déjà le cas pour `foreach` vectorisé depuis la v17s (la
  v18m du matin rend `0 249999750000.0` là où il faut `command count limit exceeded`). Corrigé :
  `VecForObjCmd`, `VecLoopObjCmd` et `TclTypedProcStraight` rendent la main à la boucle ordinaire
  (au corps) quand `Tcl_LimitTypeEnabled` (commandes ou temps). t161 : six cas TIP 759, départ vide,
  départ d'une autre forme, limites (`for` et `foreach`). Fuzz `fzfor.tcl` avec les trois écritures
  du départ et du pas (4 × 300) : 0 écart. Vérifié : 141 tests ; tests complets du cœur (51 095) :
  échecs seulement httpProxy (8, réseau) et cmdAH-24.9 (déjà là dans tous les journaux précédents) ;
  5 modes et NOLINEAR sans ÉCART ; valgrind.
* **v18m, vectorisation, point 2 : `for` compté** (3 décembre, « Tu peux passer à for » ; avant : la
  copie de trop des colonnes et les cases par défaut notées aux optimisations futures, § 5).
  **Nouveau patch du noyau** `noyau/for-compte-vectorise.patch` (`TclCompileForCmd`, dans une
  procédure seulement) : après le départ, si `TclVecForCompilable(start, test, next, body, &var,
  &bound)`, `::tcl::unsupported::vecfor TEST NEXT BODY VAR BOUNDVAR` (invokeStk1 6) puis `jumpTrue4`
  vers la fin (le `""` du résultat) ; sinon la boucle ordinaire suit, rien n'a été fait. tclTypes.c
  : `VecForParse` (`$i < <= > >= B`, B entier écrit sans zéro de tête, `$n`, `[llength $L]` ; `incr
  i ?K?`, K écrit, non nul, du bon signe ; borne ≠ i), `TclVecForCompilable` (forme ; départ `set i
  ENTIER` et borne écrite : nombre de tours connu, sous 12 aucun essai ; `TclVecCompilable` ;
  `writes` du profil sans i ni la borne ; noms rendus pour être passés en littéraux, leur recherche
  gardée dans l'objet), `VecForObjCmd` (forme gardée : 8 cases par fil vérifiées par le texte ; i et
  B entiers par `TclGetWideIntFromObj`, `[llength]` par la longueur ; nombre de tours en non signé ;
  seuils `VEC_FOR_MIN_INDEX` 12 si le corps est flottant et lit par indice (`ce->npaths > 0 &&
  ce->dxOK`), `VEC_FOR_MIN` 28 sinon ; refus d'un dépassement de la valeur de sortie ;
  `TclNewArithSeriesObj`, `TclVecEachloop(foreach VAR lseq BODY)`, puis i = a + n k). Mesures
  (instructions par appel) : seuils (4, 12, 28, 64 tours) ; à 200 tours : indice 309 k → 46 k,
  if/incr 222 k → 110 k, somme d'entiers 206 k → 114 k ; un refus coûte ~2 000 instructions (borne
  en variable ; 0 avec borne écrite). Trouvé en écrivant le test : `for {set i 0} {$i < $m} …` avec
  `m` non numérique, et `incr i 50` près de 2^63 (l'entier repasse à `-9223372036854775416`)
  bouclent sans fin dans Tcl ordinaire aussi (v18m du matin comprise) : cas retirés du test.
  t161_for_compte (nouveau) : 21 boucles (formes, départ variable, aucun tour, peu de tours, près de
  2^63 ; refus : corps qui écrit i ou la borne, pas à rebours, départ ou borne flottants, borne
  calculée, division par zéro, borne absente) comparées à `TCL_TYPE_NOVECLOOP`. Fuzz `fzfor.tcl`
  (local, non livré : 5 × 300 boucles au hasard, ~86 % vectorisées) : 0 écart. Vérifié : 141 tests ;
  5 modes (avec `TCL_TYPES_COMPACT=1` désormais) et NOLINEAR : seuls t156, t157, t160, t161
  diffèrent de la référence (étiquettes), aucun ÉCART ; tests du cœur for, while, compile, execute,
  proc*, trace, info, incr, foreach, lmap : 1 347, 0 échec ; valgrind.
* **v18m, vectorisation, point 1 : la voie complexe sans arbre** (3 décembre ; l'utilisateur : « je
  crois qu'on n'avait pas fini la vectorisation » ; état mesuré et ordre proposé : (1) programme
  linéaire de la voie complexe, par blocs quand le corps s'y prête, (2) `for` compté, (3) boucles
  imbriquées (i, j), (4) `$P(*.x)` lu dans les cases, (5) `lmap`/`lappend` dans la voie complexe,
  cumuls par blocs ; « ok. Commençons par le point 1 »). Fait (tclTypes.c seul) : `MBinApply` et
  `MFuncApply` sortis de `MEval`/`MEvalFunc` (la règle d'une opération sur des opérandes calculés,
  partagée) ; **programme linéaire** `MLProg` (`MLCompile` : pile de `MNum`, sauts
  `ML_JFALSE/ML_JMP` pour ?:, `ML_ANDJ/ML_ORJ` + `ML_TRUTH`, `ML_STORE`, `ML_POP` ; `MLRun`, cas
  courants en ligne : + - * et comparaisons de doubles non NaN, comparaisons d'entiers) ;
  **programme flottant** : `MDType`/`MDCompile` acceptent `MN_ASSIGN`/`MN_SEQ` (`MD_STORE`,
  `MD_POP`), `MDXRun` sur des doubles ; **par blocs** : `MHoistSize`/`MHoistFind` sortent les
  sous-calculs (≥ 2 noeuds) qui ne lisent aucune variable écrite, compilés à part (`hp[h]`,
  `MDRunBlock`), le résidu `dres` par `MDCompileH` (slots `nnames + h`) ; résidu `s = s op T` (op +
  - *, ou T + s, T * s) reconnu (`accW/accH/accOp`) et fait d'un trait, contrôle du non-fini à la
  fin du bloc (les T sont finis : un cumul non fini le reste). Le tout compilé une fois dans
  `VecScriptEntry` (`ml`, `dx`, `hp`, `dres`). À l'appel (`VecScriptRun`) : mode flottant si toutes
  les entrées lues sont des doubles (colonnes converties une fois en tableaux de doubles, éléments
  par `MNumOf` + forme canonique si `asIs`, valeurs fixes et de départ ; temporaires à 0.0) ; sinon
  `MLRun` ; `TCL_TYPE_NOLINEAR` revient à `MEval`, `TCL_TYPE_NOBLOCK` au flottant élément par
  élément. **Listes de boucle** : une liste de scalaires en cases (`TclCompactScalarInfo`,
  `VecCellNum`) ou un `lseq` d'entiers (`VecIntSeq`) se lit comme une colonne (`colnum[npaths +
  k]`), la variable prenant son dernier élément à la fin comme une variable absente du corps ; la
  copie d'une liste lue élément par élément passe par `TclListObjCopy`. Relevé : `rep.prog` → clé
  `program blocks|float|linear|tree` de `mapreport`, `blocks`/`elementwise` selon le programme.
  Instructions par élément (1 000) : champs `s + $a(x)*$a(y)` 524 → 92 (ordinaire 1 945) ; indices
  affines 591 → 173 (14 695) ; deux cumuls avec sqrt 1 359 → 366 (6 073) ; `if/incr` sur lseq 500 →
  307 (846) ; somme et maximum 1 227 → 453 (1 283). t160_voie_complexe (nouveau) : 15 boucles dans
  quatre réglages (défaut, NOBLOCK, NOLINEAR, NOVECLOOP), mêmes variables à la fin, programme relevé
  ; refus (division par zéro dans un bloc, dépassement du cumul, départ non canonique). Fuzz :
  fzscript (8 × 400), fzscript2 (3 × 400), **fzscript3** (local, non livré : corps flottants, listes
  de doubles jusqu'à 700 éléments ; 10 × 400, les quatre programmes servis : blocs ~55, flottant ~5,
  linéaire ~60 par graine) : 0 écart. 139 + 1 tests ; 5 modes : écarts seulement t156 `pas3` et t157
  comme avant ; `TCL_TYPE_NOLINEAR` : 0 écart sur la suite ; valgrind. Restes : `VEC_MIN` (16) des
  corps sans chemin pourrait baisser ; le résidu linéaire reste interprété (~25 instructions par
  opération) ; colonnes `MNum` puis doubles (une copie de trop pour les cases).
* **v18m, point 2 : corps en ligne droite** (3 décembre, « Oui »). Une procédure typée dont le corps
  est une seule expression, un tuple (imbriqué) de la forme du type de retour — une liste de
  longueur fixe déclarée en cases de flottants — dont chaque feuille est un calcul en flottants
  (sous-ensemble MD de `type map`) sur `$P(i.chemin)` littéraux (P paramètre `{-compact}`) et
  paramètres `{double}`, est compilée une fois (`SLProg` gardé dans `TclTypedSig.slp`, revu si le
  corps ou la génération des types change ; une copie de procédure qui partage la signature reprend
  le programme si le texte est le même) : `SLMatch` (forme du tuple contre le type, parenthèses de
  plus admises), `SLLeafAdd` (`$P(chemin)` et `$d` → `$slPk`, puis `MExpr`, `MDType` == 1,
  `MDCompile`), `SLInputOf` (rang en chiffres, décalage par `TclCompactLeafOff`, disposition
  attendue). À l'appel (`TclTypedProcStraight`, appelée par **un nouveau patch du noyau**
  `noyau/procs-ligne-droite.patch`, dans `TclNRInterpProcCore` après `InitArgsAndLocals`) : entrées
  lues dans les cases (`TclCompactCellsOf`, disposition vérifiée, rang revu) ou par `MNumOf` (double
  seulement), `MDRun` par feuille, résultat par `TclCompactNewDoubles` (cases neuves, annotation du
  type de retour), `SetRet` ; au moindre écart (entrée hors cases, rang hors liste, non fini,
  division par zéro, trace, `TCL_TYPE_OPS=off`, `TCL_TYPE_NOSTRAIGHT`) : `TCL_CONTINUE`, le corps
  s'exécute (pur). Refusés à la compilation : constantes entières mêlées (`1/2*$x`), `{int}`
  (division entière), substitutions `[...]`, retour non liste ou non flottant. Diagnostic :
  `::tcl::unsupported::straight PROC` → `1 inputs N parts M` ou `0 why … ?part …?`. Mesures 3×3 :
  `matmul@ari` 9,6 → 1,3 µs (lassign déroulé sur listes : 2,5). t159_ligne_droite (nouveau) : 300
  paires au hasard, produits en cases, `double(32)` en entrée et en sortie, division par zéro, forme
  fausse, rang hors liste, commande dans une feuille, dépassement, liste ordinaire en argument,
  trace enterstep, redéfinition ; chaque cas comparé à `TCL_TYPE_NOSTRAIGHT` (texte, `type get`,
  rangement, erreur). Fuzz `fzsl.tcl` / `fzsl2.tcl` (local, non livré ; corps au hasard, 6 000
  corps, ~1 400 en ligne droite) : 0 écart. Vérifié : 139 tests ; 5 modes contre la v18m livrée
  (écarts : t156 `pas3`, t157 comme avant) ; `TCL_TYPE_NOSTRAIGHT` : 0 écart sur toute la suite ;
  tests du cœur proc*, trace, info, apply, execute, compile, namespace, interp : 1 746, 0 échec ;
  exemples identiques à la référence (hors mesures de temps et binaires lus) ; valgrind. Reste :
  point 3 (retour à la ligne comme séparateur dans la signature) ; plus tard : produire ce programme
  depuis des boucles imbriquées de bornes constantes, retours produits (non listes), paramètres
  `{int}`.
* **v18m, produit de matrices en une expression : point 1, la lecture d'une case** (3 décembre).
  Question de l'utilisateur : pourquoi un produit de matrices ne se vectorise-t-il pas ? Réponse :
  la vectorisation ne voit qu'une boucle à la fois (n² petits produits scalaires sous les seuils en
  3×3) ; l'utilisateur propose d'écrire en Tcl une forme qui simplifie la détection (tuples, sans
  objets) et donne sa version déroulée TIP 764 `proc {matrix}matmul@ari {{matrix}M; {matrix}N}
  {((…),(…),(…))}`. Constats : (a) la liste des paramètres refuse le retour à la ligne comme
  séparateur (« missing operator ») — à corriger (point 3) ; (b) mesures 3×3 : `@ari` en cases 9,6
  µs, sans types 8,3, `lassign` déroulé sur listes 2,7, tuples `expr {((a00,a01,a02),…) = $A}` 5,3
  (cases) / 3,5 (listes) ; (c) profil `@ari` : 83 k instructions par appel, 47 % dans
  `TclTypedFieldNumber` (`CompactPathPart` redécoupait le texte `"0.0"` par `DottedNames` et
  remarchait la disposition à chaque lecture, ~1 100 instructions), 10 % dans le retour typé
  (`TclTypedProcReturn` → `TclAnnotCastText`, par le texte). Plan accepté (« ok ») : (1) lecture de
  case bon marché ; (2) compiler un corps-expression pur en programme en ligne droite (entrées lues
  dans les cases, sorties écrites dans les cases du type de retour) ; (3) retour à la ligne dans la
  signature. **Fait (1)**, sans patch du noyau : `TclCompactReadKept` / `TclCompactPathKeep`
  (tclAnnotObj.c) : 64 cases par fil (`__thread` via `SELF_TLS`, sinon `Tcl_GetThreadData`),
  choisies par l'adresse de l'objet d'index, vérifiées par la disposition (tenue : `refCount`,
  rendue par un gestionnaire de fin de fil) et le texte (≤ 39 octets) ; gardé seulement si le rang
  est écrit en chiffres et la partie un scalaire ; le rang revu contre la longueur à chaque lecture.
  `CompactPathPartOf` (tclTypePath.c) reçoit le contenu et le type déjà lus (`TclAnnotInfo` une fois
  au lieu de deux). Résultat : ~350 instructions par lecture ; `@ari` 9,6 → 5,6 µs, sans types 8,3 →
  3,5. Reste : le retour typé (~2 µs), l'arithmétique sur objets neufs (cœur de Tcl).
  t158_chemin_garde (nouveau) : 200 matrices au hasard contre `lindex`, même texte sur une autre
  disposition et d'autres longueurs (hors bornes : même message qu'avant), écritures puis relecture,
  champs nommés, vues d'un lot ; identique à la v18m livrée. Vérifié : 138 tests, 5 modes (écarts :
  seulement t156 `pas3` et t157, comme avant), fuzz fztyp, fzcomp, fz2, fzfill, fzwin, fzvec, fzblk
  et exemples matrices / géométrie / indexation identiques à la référence ; valgrind.
* **v18m, coût fixe de la voie simple** (3 décembre ; l'utilisateur, après la comparaison déroulage
  / vectorisation sur la multiplication de matrices : « Le coût fixe de la voie simple »). Profil
  callgrind (`dot` de 16 éléments × 20 000) : 1,33 G instructions vectorisé contre 0,73 G ordinaire
  — la voie simple était *plus lente* à 16. Causes : `memset` des blocs MD_BLK (256) entiers à
  chaque appel (43 %), relecture et compilation de l'expression à chaque appel (`MExpr`,
  `MDCompile`, `MICompile`, `MProgFree`), copies des listes de noms (`Tcl_DuplicateObj` +
  `SetListFromAny`), ~13 allocations par appel. Fait (tclTypes.c seul, pas de patch du noyau) : (1)
  remise à zéro de min(n, MD_BLK) cases par région ; (2) verdict `MapExprPure` gardé dans la case
  (`VecSlot.fpure/ffresh`) ; (3) **cache des programmes** `MPEntry` par texte et par interprète
  (assoc data `tclMapProg`, table vidée au-delà de 512 ; entrée tenue pendant l'appel par `refs`,
  détachée si la table est vidée en cours) : `MProg` (le `badAt` gardé en décalage), `dp`, `mi`, et
  les sous-programmes d'un cumul (`MPSubGet`, par nœud) ; TypeMapCore copie les structures et ne
  libère que ce qu'il a compilé lui-même ; (4) copies des listes de noms gardées dans la case du
  corps (`VecSlot.vdup[4]`, reprises si le texte est le même) ; (5) petits tableaux sur la pile
  (`MArena`, 2 Ko ; `MAAlloc` donne au moins 16 octets — un tableau vide pris au bout de la réserve
  avait l'adresse de sa fin et `MAFree` le passait à `Tcl_Free` : panique trouvée par `fzblk.tcl
  2`). Résultat : 0,51 G (ordinaire 0,73 G) ; par appel, `dot` 16 : 14,5 k instructions contre 26,0
  k ; `lmap` 16 : 10,2 k contre 25,9 k ; à 100 : ×6,8 et ×9,5. **Seuils** : `VEC_MIN_SIMPLE` 8 pour
  la voie simple (rentable dès ~7 pour `dot`, ~5 pour `lmap`). **Trouvé** : `VecLoopObjCmd` (la
  commande compilée `vecloop`) coupait à `VEC_MIN` 16 avant toute voie, si bien que `VEC_MIN_INDEX`
  4 et `VEC_MIN_OBJ` 10 n'étaient jamais atteints dans une procédure ; elle coupe maintenant à
  `VEC_MIN_INDEX`, `VecTypeMap` refuse avant toute copie sous 8 (sans relevé demandé),
  `VecScriptRun` refuse avant toute copie sous le plus bas seuil permis par la forme du corps ; la
  réponse `{0 L1 L2…}` est faite d'un coup. Coût du refus d'une boucle de 4 à 7 éléments à corps
  vectorisable : ~800 instructions (+8 % à 4 éléments). t156 : `pas3` (10 éléments, liste typée)
  passe d'« ordinaire » à « vectorisé » ; t157_seuils (nouveau) : voies et résultats de 3 à 16
  éléments, programme gardé avec des valeurs fixes qui changent, même message d'erreur deux fois.
  Vérifié : 137 tests ; les 5 modes comparés à la v18m livrée (seuls t156 `pas3` et t157 diffèrent)
  ; fzscript (voie complexe, 16–25) et une variante 4–23 avec `TCL_TYPE_NOVECLOOP` (les deux voies)
  : 0 écart ; fzblk, fzvec, fzvec2, fzint, fzsum, fzcomp, fz2, fztyp, fzwin, fzfill identiques à la
  v18m livrée ; valgrind. Restes du coût fixe (dot 16, ~14,5 k) : `Tcl_ObjSetVar2` des variables à
  la fin, `VecPlainVar` ×3, la case vérifiée deux fois (`VecSlotOf` : memcmp du texte), la boucle
  elle-même.
* **v18m, coût fixe et seuils** (3 décembre ; question de l'utilisateur : à partir de quand c'est
  rentable ?). Mesuré (callgrind, boucle de 16) : le coût fixe venait surtout (a) de
  `Tcl_ObjGetVar2` sur des temporaires absents (chemin d'erreur, `Tcl_SetErrorCode`), (b) de la
  liste des noms de variables relue sans cesse (va-et-vient liste ↔ nom), (c) de `getenv` à chaque
  boucle, (d) de `VecBodyForm` (type map) qui relisait le corps à chaque appel avant de refuser, (e)
  des chemins redéfaits à chaque appel ; la clé texte du cache comptait peu. Fait, sans patch du
  noyau : `VecCache` = table par texte + 64 cases `VecSlot` par adresse du `Tcl_Obj` du corps
  (vérifiée : objet, espace de noms, époque, texte par memcmp ; un objet réutilisé ne passe pas pour
  un autre ; vider la table vide les cases) ; la case garde aussi le verdict de `VecBodyForm`
  (foreach et lmap) ; `VecEnv` relit les interrupteurs quand `TclEnvEpoch` change (les tests qui
  posent `::env(TCL_TYPE_NOSCRIPTLOOP)` en cours de route marchent) ; noms des variables de boucle
  copiés une fois (`vnames`) ; lecture des variables par `TclObjLookupVarEx` + valeur directe ;
  chemins défaits une fois dans l'entrée (`pvar`, `pix`, `psub`, `colOf`). Seuils par forme
  (`VEC_MIN_INDEX` 4 : indice sur liste typée ; `VEC_MIN_OBJ` 10 : liste non typée, champs d'objets
  ; `VEC_MIN` 16 : champs en cases, corps sans chemin), le plus grand du corps. **Constaté** : un
  corps très léger (`if {$x > 10} {incr c}`) est ~20 % plus lent vectorisé à toutes les tailles (75
  contre 60 ns/élément) : l'évaluateur arbre `MEval` perd contre le bytecode sur ce qui est déjà bon
  marché. Pistes : compiler le programme M en suite linéaire d'opérations (comme MDOp de type map),
  ou refuser les corps trop légers d'après le profil ; et la piste « cumuls additifs par blocs » (le
  comptage conditionnel est associatif).
* **v18m, étape 3 du plan des chemins : indices affines** (3 décembre ; « affine » expliqué à
  l'utilisateur : a·i + b, une droite ; ($i+1) % $n : une droite repliée, traitée comme « affine
  modulo n »). Profil : `VecLindexAt` reconnaît `[lindex $P IDX ?K?]` (la vraie commande lindex, P
  variable simple, K entier écrit) ; `SpValue` l'accepte (`set v [lindex …]`), `ProfLassignCmd`
  accepte `lassign [lindex $P IDX] x y` (→ `x = [lindex $P IDX 0]` …), `SpPathRewrite` le remplace
  par `$vecPk` avec l'entrée à trois éléments `{P IDX K}` (les entrées `{a x}` de l'étape 2 en ont
  deux ; `SpPathPlaceholder` déduplique). Pureté (`TclScriptProfile`) : IDX affine par `VecIdxParse`
  (mot nu au format de lindex : X, X+Y, X-Y avec X, Y entier ou $v — `$n-1-$i` refusé car lindex le
  refuserait ; ou `[expr {E}]` / `[(E)]` lus par un petit analyseur récursif
  `VipSum/VipTerm/VipFactor` en forme linéaire `VecLin`, `% m` final par entier ou variable) ; P ni
  une variable d'indice écrits par le corps. Boucle : `VecScriptEntry.pidx` (indices analysés une
  fois) ; `VecScriptRun` : exactement une variable de boucle dans l'indice (coefficient a), les
  autres lues à l'appel (b), modulo > 0 ; la suite des i par `VecIntSeq` (un `arithseries` lu par
  ses deux premiers éléments ; sinon des entiers) ; indices calculés en C sans dépassement, modulo
  au signe du diviseur ; `VecGatherNums` : bornes (hors bornes → boucle ordinaire, lindex rendrait
  {}), cases (vue du champ K ou liste de scalaires, `VecCellNum`), objets typés ou non (élément puis
  sous-élément K), `MCanonText` si asIs. Mesures (10 000) : aire style geo_brut ×2 (non typé), ×6
  (objets), ×21 (cases) ; lissage ×18 ; paires ×16. Test t156 : profils, 18 cas fixes (dont hors
  bornes, liste non entière, liste courte, modulo négatif), 200 indices tirés au hasard contre
  `TCL_TYPE_NOSCRIPTLOOP` : 0 écart. Non fait : boucles imbriquées (indices en i et j), `for`
  compté, `lmap`.
* **v18m, étape 2 du plan des chemins** (3 décembre) : `scriptprofile` lit les chemins. `SpValue`
  accepte `$a(index littéral)` ; `ProfLassignCmd` (`lassign $a x y` → `x = $a(0); y = $a(1)`, table
  `cmdProfiles`) ; `SpPathRewrite` (dans `TclScriptProfile`, avant `TclExprProfile`) remplace chaque
  `$a(chemin)` littéral de l'expression équivalente par `$vecPk` (un par couple variable-chemin) et
  remplit `paths {vecP0 {a x} …}` ; `vecP<chiffre>` réservé. Boucle : `VecScriptEntry.paths` ;
  `VecScriptRun` lit chaque colonne par `VecColumnNums` en `MNum` : cases de produits →
  `TclCompactFieldColumn` (une vue) puis `TclCompactScalarInfo` (pas, genre, taille) ; objets →
  champ par rang (`TclTypeFieldIndex`, ou rang écrit) dans le contenu de chaque élément, un passage
  ; sinon lecture de chemin `*.chemin` puis éléments ; asIs → `MCanonText` sur les objets. La
  variable de boucle n'est découpée (`GetElements`) que si le corps la lit (`VecBodyReads`) ; sinon
  pas de copie, longueur sur `TCL_ANNOT_CONTENT`, et à la fin son dernier élément par
  `TclTypePathRead(…, "end")`. **Deux pièges trouvés** : (1) **un use-after-free présent depuis la
  v18l** : `VecPlainVar(interp, vv[0])` (la recherche de la variable) peut changer la représentation
  de la liste des noms `objv[1+2k]` et libérer `vv[0]` ; il était sans effet tant que rien ne
  relisait `vv[0]` ; le nom est maintenant copié avant ; il causait aussi des lenteurs (lecture d'un
  objet libéré réutilisé : génération du texte d'une liste entière). (2)
  `TclTypePathRead`/`PathRead` rendent leur résultat AVEC une référence (l'appelant la relâche) : ne
  pas en ajouter. Mesures (10 000 points) : objets ×1,8 à ×7, cases ×3 à ×4 contre la boucle
  ordinaire. Test t155 : profils, 8 corps fixes sur objets et cases (champs double, int(u,8),
  int(s,32), par nom et par rang), 300 corps tirés au hasard contre `TCL_TYPE_NOSCRIPTLOOP` : 0
  écart.
* **Perspectives notées pour plus tard (3 décembre, à la demande de l'utilisateur)** — édition des
  arbres : (1) constaté : ajouter, insérer, supprimer, remplacer des nœuds marche déjà par les
  commandes de liste sur la collection de l'arête (`ledit T(<1>fils) 0 -1 $n`, `ledit T(<1>fils) 0
  0`, `lpop`, `lappend`, `lset`, `set T(<1><end+1>) …`, `set B(<g><d>) nil`), le type vérifiant
  chaque écriture ; à documenter dans le MANUEL (un paragraphe « éditer un arbre »). (2) `unset
  T(<1><0>)` pour supprimer « ce nœud » : retire l'élément de la collection si l'arête finit par une
  collection (liste ou dict), met la seule variante littérale (`nil`) si elle finit par un champ de
  somme, sinon erreur ; demande un patch du noyau (aujourd'hui « variable isn't array » : `unset` ne
  passe pas par les chemins typés), nouveau patch en fin d'ORDRE.txt. Insertion : garder `ledit
  T(<1>fils) i i …` (ne pas détourner `ledit T(<1><0>)`). (3) **forme linéaire** d'un type récursif,
  comme `{-compact}` : préordre, une colonne par champ (en cases), taille du sous-arbre par nœud ;
  un sous-arbre = une tranche contiguë (supprimer/greffer = retirer/insérer une tranche + corriger
  la taille des ancêtres) ; `<**>v` = une colonne de cases (vectorisable directement) ; sauts =
  calcul d'indices (premier enfant = suivant, frère = + taille) ; passage d'une forme à l'autre par
  `type cast`. Intérêt : arbres plus lus que modifiés. Chantier à part ; il concerne l'étape 4 du
  plan des chemins (lecture des cases), pas l'étape 2.
* **v18m, sauts des types récursifs** (3 décembre ; syntaxe proposée par l'utilisateur :
  `T(<0><2><1>v)`, `T(<g><d><m>v)`, après une première idée `T(0>0)` qui ne marchait que pour un
  type simplement récursif). **Arêtes** : `EdgeWalk` (tclTypes.c) dans `TclTypeProfileOf` pour un
  type récursif : les chemins de T vers T par champs, variantes, éléments de liste, valeurs de dict
  (`TclTypeEdge` / `TclTypeEdgeStep` dans le profil : sorte, rang, nom emprunté, type où se fait le
  pas) ; un cycle qui ne repasse pas par T n'est pas suivi ; `typeprofile` → `edges`. Pas de
  récursion mutuelle possible (pas de référence en avant). **Lecteur** : `HopRewrite`
  (tclTypePath.c, appelé par `CompileIndex` si le texte contient `<` ou `>`) réécrit `<` en `\x02.`,
  `>` en `.\x03`, `<>` `<*>` `<**>` en `\x05` `\x06` `\x07`, avec des points ajoutés autour d'un
  saut ; portées substituées et 'clés' "étiquettes" recopiées, portées décalées ; `EvalLeaf` fait de
  ces noms d'un octet les sortes `IS_HOPB/HOPE/HOPANY/HOPALL/HOPDEEP` (HOPALL/DEEP posent multi). Un
  tuple dans un saut se distribue comme ailleurs. **Résolution** : `CompiledPath.hops` ; `PathRead`
  et `PathWrite` appellent `HopResolveSet` avec le type de la valeur (forme partagée, `HopSetFree`)
  ; `HopResolvePath` suit le type statique (`StaticStep` : listes, dicts, produits, sommes avec
  transparence de la charge) ; `HopEmit` choisit l'arête dont les pas lisent tout le contenu (un nom
  = un champ ou une variante de l'arête, facultatif ; chaque collection prend un pas ; un indice de
  liste doit en avoir la forme) et l'écrit en pas ordinaires. **Parcours** : `<*>`/`<**>` restent
  des pas lus par `ReadSteps` (`HopChildren` : chaque arête suivie sur la valeur, variantes absentes
  et enfants littéraux sautés ; `<**>` en préordre) ; refusés en écriture. Piège corrigé : le nœud
  passé à `HopChildren` peut avoir 0 référence, ne pas le mettre dans un `TclObjVec` (sa libération
  le détruit). `pathprofile` résout les sauts avec le type (`children`, `descendants` pour les
  parcours) et traverse les variantes (`StaticStep`). Constaté en route : sur une somme, `B(g.d.v)`
  traversait déjà les variantes ; un index substitué (`B($p)`) reste un seul nom (le test passe par
  `eval`). Message peu clair laissé : un saut qui tombe sur `nil` puis lit `v` dit « bin has no
  variant "v" ». Test t154 : arêtes, lectures, erreurs, écritures, profils, 200 arbres et arbres
  binaires tirés au hasard (sauts contre chemins ordinaires en lecture et en écriture, `<**>` contre
  une procédure récursive en préordre, `<*>` contre la liste des enfants) : 2 955 comparaisons, 0
  écart.
* **v18m, profil des types** (3 décembre, demandé par l'utilisateur avant l'étape 2 des chemins) :
  un type ne change jamais (vérifié : redéfinition refusée, même identique ; pas de référence en
  avant ; seule l'auto-référence) → `TclTypeProfile` (tclTypes.h) dans `TclType.profile`, calculé
  une fois par `TclTypeProfileOf` : à la fin de la commande `type def` (APRÈS `compactWanted`, posé
  hors de `TypeDefine` : le calculer dans `TypeDefine` donnait `polyc` sans cases), ou à la première
  demande (types anonymes) ; libéré dans `FreeTypeData`. Drapeaux `TCLTP_*` (INT, DOUBLE, NUMERIC =
  `SimpleNumericContract` via `TclTypeSimpleNumeric`, CELLS, WANTCELLS, RECURSIVE par
  `ProfileCycle`, BARE = `TclTypeBareElem`, FIELDS_SCALAR, FIELDS_SAME, PRED, PRED_NUMERIC =
  `PredNumOf` pour chaque niveau, PRED_GLOBALS, FIXEDLEN), feuilles à plat (`TclCompactFlat`, compte
  par `TclCompactLeafCount`, nouveau, tclAnnotObj.c), table des champs (première feuille, nombre).
  Commande `::tcl::unsupported::typeprofile TYPE`. Lecteurs passés au profil : l'écriture sur place
  (tclTypedVar.c) et `VecNumericContract` (accumulateurs des boucles vectorisées), qui avait sa
  propre copie de la règle sans `metaMask` : une seule règle maintenant. Gain de vitesse : non
  mesurable (la marche remplacée était courte) ; l'intérêt est la source unique. Le profil de chemin
  (`PPPath`) compte encore ses feuilles lui-même : gardé indépendant tant que t153 s'en sert de
  témoin. Test t153 : profils de 26 types, et confrontation à ce que fait le code : décalages des
  champs contre `pathprofile`, rangement réel après `type cast`, règle nue contre `foreach`,
  accumulateur typé vectorisé ou non contre `numeric`, champ substitué contre `fieldsScalar`,
  récursif sans cases, 150 produits tirés au hasard (474 champs, pas, rangement) : 0 écart.
* **v18m, étape 1 du plan des chemins** (3 décembre, plan décidé avec l'utilisateur le 30 novembre :
  même méthode qu'`expr` pour le lecteur de chemins ; étapes : (1) `pathprofile` en diagnostic, (2)
  `scriptprofile` lit les chemins (`$a(x)` sur une variable de boucle, `$P(*.x)` en position de
  liste), (3) indices affines (`lindex $P $i`, `lassign [lindex …]`, `P($i+k)`, modulo, `i` sur
  `lseq`), (4) la voie complexe lit ce que le profil décrit (cases, champs sur objets)). Fait :
  `TclPathProfile` / `::tcl::unsupported::pathprofile INDEX ?TYPE?` (fin de tclTypePath.c) :
  `PPSourceIndex` repère les substitutions du texte source (`Tcl_ParseVarName`, `PPBracketLen` par
  `Tcl_ParseCommand` imbriqué) et en fait des portées opaques (`TclPathIndexNew`) ; `PPSubstProfile`
  (var, array element, expr par `TclExprProfile` pour `[(E)]` et `[expr {E}]`, command impure) ;
  `CompileIndex` puis `PPPath` parcourt les pas avec le type déclaré (rôles, type rendu, `read` :
  `cells stride/offset` par `TclCompactFlat` et le décompte des feuilles `PPLeaves`, `elements`,
  `gather`, `per element` ; champ substitué : `offset at run time` si tous les champs sont
  scalaires) ; forme globale (`shape`, `count`, `tree`), pire `read`. `::tcl::unsupported::storage
  VALUE` (tclTypes.c) : rangement réel du contenu. Test t152 : descriptions, substitutions, erreurs,
  confrontation à la lecture réelle (type, nombre, erreurs, vue de cases réelle ⇒ profil en cases)
  sur 120 cas fixes et 2 400 lectures tirées au hasard : 0 écart. Trouvé en route : (a) **fuite
  ancienne** : `FastChain` lisait un élément d'une liste abstraite (`lseq`) par `Tcl_ListObjIndex`,
  qui rend alors un objet neuf (pas prêté) ; corrigé (les listes abstraites prennent le chemin
  général) ; (b) **le lecteur réel copie là où la disposition permettrait une vue** : sur une liste
  de produits en cases, `1:end:2.x`, `*.0` (champ par rang) et `2:5.(x,y)` rassemblent dans une
  liste neuve, alors que `*.x` donne une vue ; une tranche ou `*` d'éléments entiers donne une liste
  de vues d'éléments ; une tranche d'une liste en objets recopie les pointeurs (pas de vue) ; à
  reprendre avec l'étape 4 ; (c) **perte par `expr`** : `expr {c ? [list $r] : $r}` convertit une
  liste d'un élément qui ressemble à un nombre (`3.0`) ; la représentation de liste disparaît, et
  avec elle l'annotation de l'élément (pied ordinaire de Tcl, signalé à l'utilisateur, rien de
  changé) ; (d) rappel : `foreach` rend nus les scalaires simples (règle nue `BareLoopElem`),
  `lindex` garde leur type.
* **v18l, vocabulaire** (30 novembre, décidé avec l'utilisateur) : trois façons d'exécuter une
  boucle, **évaluée** (appelée par son nom, son C, sans bytecode en ligne), **compilée** (bytecode,
  le seul sens de « compilé » désormais), **vectorisée** (la boucle entière en C sur des nombres
  bruts, sans variable Tcl écrite pendant la boucle). Deux sortes de vectorisation, d'après le latin
  (*simplex* : d'un seul pli ; *complexus* : plié ensemble ; une boucle est un pli, *fold*, dont
  l'état est fait des variables écrites) : **simple** (éléments indépendants, ou état combiné par
  une seule opération `s ⊕ e` : par blocs, la combinaison seule dans l'ordre, au bit près : `type
  map`, `-sum/-min/-max`, cumuls) et **complexe** (pli par pli, élément par élément : `pass script`)
  ; le repli = la boucle ordinaire depuis le début. Code : chaînes `compiled double` → `vectorized
  double`, `not compiled near` → `not vectorizable near`, `compiled subset` → `vectorizable subset`
  ; champ `vectorized simple|complex|no` dans `type map -report` et compteur `vectorized …` dans
  `mapreport` (`MapRepVecKind`). Noms internes inchangés (`TclVecCompilable`, `MDCompile`). Tests :
  t136, t147, t151 revus. MANUEL (§ « Évalué, compilé, vectorisé »), 764.md. Conséquence pour le
  plan : « cumuls additifs par blocs » = rendre simples des corps aujourd'hui complexes (compteurs
  `incr` sous `if` : variable par variable, un état qui se combine).
* **v18l, étape 3** (30 novembre) : les boucles au corps pur s'exécutent. `VecScriptLoop`
  (tclTypes.c, enregistrée après `typemap` dans le registre des boucles) : un `foreach` dont le
  corps est pur pour `TclScriptProfile` (pas de `lappend` encore) est exécuté en nombres bruts,
  élément par élément : l'expression équivalente est lue par l'analyseur de type map étendu
  (`MProg.stmts` : `MAssign`, `MSeq`, nœuds `MN_ASSIGN`, `MN_SEQ`, évalués par `MEval` sur un
  tableau de variables à nous) ; `incr` se traduit `v = vecIncr($v, N)` (fonction interne `MF_INCR`
  : deux entiers sans débordement, sinon la boucle ordinaire ; le nom `vecIncr` écrit par
  l'utilisateur rend le corps impur). Gardes : variables libres ou de contrat numérique simple, non
  tracées, existantes et numériques (sauf temporaires) ; une affectation qui peut garder un opérande
  tel quel (`v = $w`, `max`, `?:`) exige l'écriture canonique des nombres lus (`MCanonText`). Rien
  n'est écrit avant la fin ; écriture finale par les contrats, tout remis si refus ; tout échec →
  boucle ordinaire depuis le début. Le corps analysé est gardé (cache par espace de noms et texte,
  `compileEpoch`, 512 entrées) : sans lui, 20 éléments coûtaient 11 µs au lieu de 4. Compilation :
  `TclVecCompilable` accepte aussi un corps pur. Relevé : `pass script`, et pas de double refus
  quand type map a déjà relevé le sien. Gains mesurés (2·10⁵ éléments) : ×2,4 à ×3,8 (somme et max,
  temporaire, `if/elseif` avec `incr`, `if` à deux affectations). **Bogue ancien trouvé par le
  fuzz** : l'analyseur de type map écrivait `g->n[r].b = MExpr(g)` alors que `MNew` peut déplacer
  `g->n` (au-delà de 32 nœuds) : corrigé (10 sites, une variable intermédiaire). Fuzz
  (`/tmp/inter/fzscript.tcl`, comparé à `TCL_TYPE_NOSCRIPTLOOP=1`) : plus de 7 000 corps, aucun
  écart. t151. Reste : `lappend` (collecte), cumuls additifs par blocs, `lmap`, `for` et `while`,
  `break`/`continue`, `switch`.
* **v18l, étape 2** (30 novembre) : chaque commande rend le diagnostic de sa vectorisabilité.
  `TclScriptProfile` (tclTypes.c, sans patch du noyau) traduit un corps, commande par commande, en
  une expression de la TIP 759 équivalente (`set v [expr {E}]` → `v = (E)`, `set v $w`, `incr v ?N?`
  → `v = $v + (N)` avec `v` relevée entière, `expr {E}` et `(E)` tels quels, `if/elseif/else` → `?:`
  imbriqués sur les corps traduits, `lappend L W` → collecte de `L`, les `W` comptés comme lus) puis
  l'analyse par `TclExprProfile`. Table `cmdProfiles` indexée par la procédure C (commande redéfinie
  : plus de profil ; une extension pourra s'y inscrire). Champs en plus : `expr` (l'expression
  équivalente), `command` (celle qui rend impur), `collects`, `integers`.
  `::tcl::unsupported::scriptprofile SCRIPT`. Tout corps que la boucle compile aujourd'hui est pur ;
  en plus, désormais reconnus : plusieurs accumulateurs, temporaires, `incr` multiples, chaînes
  `if`, collectes `lappend`. t150. Pas encore utilisé par la compilation : l'exécution vient avec la
  traduction de l'arbre (suite du plan). Discuté : un choix par signature (détecter vecteur,
  matrice, complexe…) écarté par l'utilisateur : les types déclarés servent à affirmer, la détection
  est trop fragile (VecTcl doit interdire l'espace dans un scalaire : exemple ajouté au MANUEL et à
  764.md).
* **v18l, étape 1** (30 novembre) : `expr` diagnostique sa vectorisabilité. Plan discuté avec
  l'utilisateur (la détection actuelle relit le texte trois fois, par trois analyseurs ; `expr {s =
  $s + E}`, plusieurs accumulateurs, temporaires, et les formes de la TIP 759 n'étaient pas
  candidates ; `for` et `while` jamais compilées ; une boucle écrite dans `expr` est compilée comme
  une commande, son corps reste un script, la même détection s'y applique). Étape 1 faite :
  `TclExprProfile` (tclCompExpr.c, **noyau/expr-profil.patch**) tire le profil de l'arbre de
  `ParseExpr` : `pure`, `why`, `statements`, `reads`, `writes`, `carried` (accumulateurs, et écrits
  sous condition), `temps`, `folds` (`s = $s + E`, parenthèses admises, `s` lu nulle part ailleurs),
  `conditional`, `funcs` ; `::tcl::unsupported::exprprofile EXPR`, avec `mapexpr`, le verdict de
  l'analyseur de type map pour comparer. Accord au hasard : aucun écart, sauf `${x}` et `Inf`
  qu'expr lit et que le lexique de type map refuse (le profil, plus large, est juste). t149. Étapes
  suivantes (plan) : 2. traduire l'arbre d'expr vers la représentation de type map, avec affectation
  et séquence (un seul analyseur) ; 3. cumuls additifs par blocs, récurrences élément par élément ;
  4. gardes étendues à toutes les variables écrites ; 5. écriture finale par les contrats, reprise
  ordinaire si échec ; 6. le profil rangé avec le bytecode du foreach. Puis : boucles imbriquées,
  `for` compté, `while` à condition pure ; `if`/`elseif`/`else` purs (affectations gardées, erreurs
  seulement de la branche prise, entier/double mêlés, variable peut-être jamais écrite), `switch
  -exact` d'un `{int}` sur entiers littéraux (`switch` compare des chaînes : sinon décliner),
  `continue` puis `break`. Question de langage laissée de côté par l'utilisateur : corps de boucle
  en contexte d'expression dans `expr`.
* **Performance d'une variable typée (v18k, mesuré)** : Σ(x²+y²) sur 10⁶ doubles, `foreach` + `expr`
  : 37 ms nu, **194 ms avec un accumulateur `{double}s`**, 11 ms en `type map -sum`. Cause : la
  boucle cumulée (`set s [expr {$s + E}]`) est compilée en C (`VecTypeMapRun`, pli de `type map`),
  mais `VecPlainVar` refusait toute variable typée. Corrigé : `VecNumericContract` accepte un
  accumulateur d'un scalaire numérique simple (int, double, ou un nominal sur eux, sans prédicat,
  bornes, binaire, famille) : le cumul se fait en nombres nus, seule la dernière valeur s'écrit par
  le contrat ; si elle échoue, la boucle ordinaire reprend depuis le début et donne l'erreur.
  Résultat : 35 ms typé (comme nu) ; `{mm}s` sur 2·10⁵ : 47 → 1,6 ms. Et l'écriture sur place d'un
  nombre nu dans la variable (`TclTypedVarPrepareWrite`, 23/11) s'étend aux nominaux numériques
  simples (`SimpleNumericContract`) : boucle ordinaire `{mm}s` 47 → 22 ms (nu : 10-13 ms). Reste :
  lire `$s` annoté passe par `ExecuteExtendedBinaryMathOp` (environ 1,2 à 1,5× en boucle non
  compilée) ; écrire une chaîne non convertie dans `{double}s` la valide (2×, voulu). t147, dernière
  section : résultats identiques à `TCL_TYPE_NOVECLOOP=1`. Discuté avec l'utilisateur : JIT d'`expr`
  ; avis donné : les types connus d'avance sont ce qui manque à un JIT ; d'abord étendre
  l'évaluateur de `type map` aux expressions sur locales typées (nombres bruts, sans pari), le JIT
  natif en dernier.
* **Chantier à venir : `type eval` et les unités** (29 novembre, après v18k, discuté avec
  l'utilisateur, rien d'écrit). Point de départ : les exemples d'Ashok (`incr a $c`, `expr {$a +
  $c}` mêlent mm et kg ; EIAS : la commande ne voit que des nombres). Replis existants : signature
  typée (`proc {mm}plus {{mm}x; {mm}y}`), `type match` avant le calcul, `type is`. Prototype en Tcl
  : un espace `typed` qui remplace les opérateurs de `tcl::mathop` (forme préfixe, `namespace path
  ::typed`) ; `+ - < > <= >= == !=` vérifient par `type match`, `* /` gardent le type devant un
  nombre nu ; résultats vérifiés sur v18k. Décidé : **dans un `type eval`, la conversion se fait
  d'office** (la commande l'annonce pour son bloc ; hors du bloc, la règle v18g reste : `cast` =
  erreur avec indice). À décider : vers quel type convertir (celui de gauche, ou un type commun
  quand les règles existent dans les deux sens). À penser par l'utilisateur : `*` et `/` combinent
  les unités (`mm·mm`, `m/s`) au lieu de les comparer : il faudra une interface de types composés
  (exposants par unité de base, nom quand il existe, simplification `m/s · s` → `m`) ; les fonctions
  ont une signature (`sin` attend des `rad` et rend un nombre pur, `sqrt` d'une aire rend une
  longueur, `atan2` de deux longueurs rend des `rad` ; `deg` → `rad` d'office dans un `type eval`),
  déclarable comme une procédure typée dans `tcl::mathfunc`. Mise en œuvre envisagée : compiler
  `expr` avec ces règles (le compilateur d'expressions de `type map` en a la structure). Bogue
  trouvé et corrigé dans v18k : `expr {c is mm}` valait 1 pour une variable `{kg}c` (`IsOpObjCmd`
  prenait `TclTypeIncludes`, l'inclusion structurelle) ; il suit maintenant `type is`
  (`TypeIncludes`) : un `mm` n'est pas un `kg`, même tous deux d'`int` (t147, dernière section).
* **v18k** (29 novembre) : notes et types ensemble, décidés avec l'utilisateur. (1) Les notes
  suivent la valeur à toute profondeur : écriture par chemin (`PathWrite`/`SetIn`,
  `TclAnnotCarryData` : seulement les notes-données, une étiquette `{point/x}` en attente reste au
  constructeur), champs d'un produit (`BuildProductEx`, `FieldAt`, `FastAllParts`, `TypedListOf`) ;
  un élément noté prend l'écriture canonique (`NormContent`), un entier sans texte typé double
  s'écrit `7.0` (6 sorties revues : t80, t82, t101, t127, t134, t135). (2) `type parse` : les notes
  du texte sont des données (`TclAnnotAddNotes` ; `{mm@src=capteur}` était lu comme un type), une
  partie groupée ou citée est relue en syntaxe de notes. (3) Ce qui sort d'une collection typée
  garde son type, posé à la sortie (règle de l'utilisateur ; typer chaque élément à l'entrée écarté
  : mémoire, cases) : `TclAnnotElemLike`, `TclAnnotCollLike` (tclAnnotObj.c) ; `lrange`, `lreverse`
  (vue liste), `lsort`, `lsearch -inline`/`-all -inline`, `dict get`, `dict for`, `dict values`,
  `dict filter` (**noyau/collections-typees.patch**) ; un élément noté d'une list.T sort typé
  (`TypeNotesOnly` dans `AnnotWrapElems`) ; une collection nominale/à longueur garde son type si la
  tranche y entre. Laissé (v16s) : les scalaires de base restent nus dans une boucle. (4) `type
  canonic`/`type parse` : options `-type -notes -value -deep -list` (`TclTypeCanonicObj`,
  `TclTypeParseCanonic`, `CanonElem`, `ParseElem`, `StripDeep`, `CanonList`, `ParseList`) ; en
  profondeur, un élément écrit en préfixe ses notes et, sous any, son type (`{}texte` échappe un
  scalaire en forme de préfixe ; liste sans type notée : `{list}`) ; `-notes` seul rend maintenant
  les notes seules (ancien sens : `-type -notes`, t110 revu) ; `-list` : `{type notes valeur}`
  (proposition de l'utilisateur, pour lassign / tuple). API publique proposée (critiques sur
  l'absence d'API) : `Tcl_GetCanonicObj`, `Tcl_ParseCanonicObj`, `TCL_CANON_*` dans
  tclAnnotatedApi.h (cale). Limite : `type parse -value` d'un type inconnu laisse les préfixes des
  éléments. (5) Détecteur de pertes : `::tcl::unsupported::annotlost on|off|get|clear`,
  `TCL_TYPE_TRACE=lost` (`FreeAnnotated`, conversion = `length != -1`) ; il a trouvé `binary format
  i/w/a*`, `wide()`, et toute chaîne typée prise comme motif, script, nom de commande, option,
  sous-commande, canal, encodage, espace de noms, format d'horloge :
  **noyau/annot-conversions.patch** (le lecteur travaille sur le contenu). Bogue de Tcl 9 trouvé en
  route : `lsort` testait `getElementsProc` sur `objv[1]`. Limites : une valeur typée prise comme
  nom de variable dans un proc (accès compilé ; au global l'annotation reste) ; le type d'une
  extension (`Tcl_ConvertToType`). Repli retenu avec l'utilisateur : garder typé côté Tcl, passer
  une copie nue `[type canonic -value $v]` aux extensions (vérifié ; `string cat $v` rend le même
  objet et ne protège pas). Bruit du détecteur : `lpop`/`lset` d'une liste typée convertissent puis
  retypent (coût, pas une perte). Tests : t147 (nouveau), t148 (nouveau, aller-retour au hasard) ;
  tests_tclsh (128) dans tous les modes, valgrind, fuzzers, noyau. Discuté, non fait : `chan
  configure -types canonic`, retyper par le contrat après une extension.
* **v18j** (29 novembre) : valeurs de notes calculées entre accolades, décidées avec l'utilisateur
  (son argument : les accolades d'`expr` et d'un corps de `proc` sont littérales pour le parseur,
  c'est la commande qui substitue ; une annotation fait de même). `TclAnnotSubstText`
  (tclAnnotObj.c) : dans un texte d'annotation, `=$nom`, `=${nom}`, `=[script]` (valeurs seulement ;
  dans `{T@notes}`, la partie notes) sont substitués une fois, quand le mot est évalué, dans la
  portée de l'auteur ; chaque valeur est rangée citée (`NoteAppendWord` cite aussi `$` et `[` :
  jamais resubstitué par annotate/annotated). Appelé par `AnnotRawObjCmd`, `TclAnnotateValue`,
  `TclAnnotCastText` (→ chemin général) et `TclSubstTokens` (évaluation directe :
  **noyau/notes-substitution.patch**, en fin d'ORDRE.txt). `AtSplit` prend le premier `@` ;
  `AtNotes` lit la syntaxe des notes quand la partie notes cite ou groupe. À l'expiration, le texte
  ÉCRIT d'une annotation qui se lit comme plusieurs notes (`{a,b}5`) est rangé feuille par feuille
  (`NoteAppendSplit`) ; une note déjà dans la pile (annotate, `{@a%2Cb}` relu) reste entière. Test :
  t146, section v18j.
* **v18i** (29 novembre) : les notes arborescentes, décidées avec l'utilisateur. Les feuilles
  restent rangées à plat (`a.b=v`) ; `note get` les regroupe (`GroupText`, forme de te::EcrireNotes
  : clés triées, `a.b`, `a.(b,c)`) ; `note get VALEUR CHEMIN` (`NoteGetCmd`) rend une branche (son
  sous-arbre) ou la valeur d'une feuille, erreur `no note` pour un chemin absent ; `note dict
  ?-paths? VALEUR` (imbriqué, ou plat `{chemin {valeur}|{}}`) ; `note merge DE VALEUR` (héritage
  écrit, la valeur l'emporte ; aucun héritage implicite, dans le noyau ou ailleurs). Une note qui
  n'est pas un mot (« int(u,8) », « a,b ») s'affiche citée. Corrigé : la citation d'un mot non ASCII
  (`NoteAppendWord` ajoutait octet par octet). texte_enrichi passe au noyau : `te::LireNotes` =
  `note dict -paths [note set $t {}]`, `te::EcrireNotes` = `note get [note set …]` ; son parseur
  (te::Suite, te::Note, te::Jeton) a disparu, test.out inchangé hors messages d'erreur et `#1d2433`
  non cité. Test t146.
* **v18h, suite 2** (28 novembre) : le parseur et le compilateur de la page wiki récrits en types :
  `exemples/tutoriel/indexeur.tcl` (+ `indexeur_essai.tcl`, = t145). Même architecture que la page
  (tableau de noeuds, opérandes à part, `incomplete` + `p.prev` sans pile, parcours à marques sans
  récursion, script Tcl en sortie) ; le tableau est un `list.noeud`, chaque accès un chemin (`set
  N($n.p.parent) …` au lieu de lindex/dict set/lset). Corrigé : `set L(end+1) v` sur une liste typée
  vide (`ListIndex`, tclTypePath.c : end = -1 pris pour « aucun index »). **Trouvé, à décider avec
  l'utilisateur** : v16t (`AnnotListView`) fait d'une valeur typée scalaire UN élément de liste :
  `llength [type cast string "a b"]` vaut 1, `join` d'un champ `{string}` ne le relit pas comme
  liste. C'est une entorse à EIAS (la chaîne « a b » a deux éléments) ; contournée dans l'exemple
  par un champ `{list}items`.
* **v18h, suite** (28 novembre) : traduction en types de la page wiki de l'utilisateur *A better way
  to do indexation* (https://wiki.tcl-lang.org/page/A+better+way+to+do+indexation) :
  `exemples/tutoriel/indexation.tcl` (= t144). Tous les exemples de lecture de la page passent, y
  compris l'exemple 8 marqué NOK sur la page. Corrigé : `(*$x)` — le dépliage fondu dans une
  parenthèse débordait sur le groupe parent (`$L((*$rows).c0,(*$rows).c1)` rendait une liste plate)
  ; la parenthèse refermée remet `shape.splat` à 0 (tclTypePath.c, `ApplyIndexOperator`,
  OPEN_PAREN). Observé, laissé : une lecture multiple rend une `list<double>` typée, qui n'entre pas
  dans un produit de doubles, même par `type cast` (« unknown way ») ; il faut `set {rangee}R
  {*}$V(r0,r1,r2)`.
* **v18h** (28 novembre) : **l'annotation, une option.** Modèle décidé avec l'utilisateur : une
  annotation sur une valeur s'adresse à la commande qui reçoit le mot, qui décide de son sens (comme
  une option) ; six comportements types qu'une commande documente argument par argument : nom
  (contrat), valeur construite (type), option (lue par note get), conservée (list, éléments, valeurs
  de dict), ignorée, étiquette. Une commande ne sait pas d'où vient un objet ; elle sait si
  l'annotation est fraîche et le rôle de ses arguments ; l'origine (jetons annotated_var…) reste une
  information du compilateur, jamais sémantique. Code : (1) `TclAnnotSettle` : dans un constructeur,
  un nom inconnu (hors `@nom` et `P/f`) est une erreur `unknown type ... must be a known type` ; une
  valeur typée passe par `ConstructorCast` → `TclTypeCastAnnot` (tclTypes.c : l'implicite, puis
  `TypeCastEx` en mode 2 « annotation » : sans règle `type convert`, sans forme, sans changement de
  chaîne ; deux nominaux sans lien → CONTINUE), sinon `type mismatch: ... use type cast T` ; de
  variante à variante : erreur. Drapeaux : `TCLA_SETTLE_CAST` (type cast, type match côté cast, type
  parse, type canonic : l'ancien comportement), `TCLA_SETTLE_VIEW` (foreach, lassign, lmap, dict
  for/map : `{list}`/`{dict}` d'un produit par `TclTypeCast`). `type {T}mot` (`TclAnnotCastWord`) =
  type assign, sans conversion. (2) Paramètre non typé : `TclTypedVarBindArg` → `TclAnnotExpireArg`
  (expiration sur place, étiquettes gardées comme notes). (3) Notes = données : `TclAnnotCarryNotes`
  et les notes de `{T@notes}` posées sous une marque ; `type parse` rend ses notes expirées
  (`TypeParseCmd` enveloppe) ; list.any garde un élément noté (`TCLA_EMPTY` seulement pour `{}`).
  (4) `note set|add NOTES VALEUR` : parseur C de la syntaxe de texte_enrichi (`NotesParse`, feuilles
  `a.b=v`, la dernière l'emporte, citations `"…"`) ; `note has`/`delete` par chemin (`NoteMatches`).
  `note get` garde sa forme texte (c'est la syntaxe). (5) `annotate NOTES VALEUR` (feuilles empilées
  en attente, texte non lisible = une seule annotation, `{}` = retirer le type) et `annotated
  VALEUR` ; le résultat survit à la fin de sa propre commande (`RefData.handOff`,
  `TclAnnotExpireFrom`) et expire avec celle qui le reçoit (sinon, en évaluation directe, il
  expirait avant le `set`). (6) `type var NOM` (`TclTypedVarTypeOf`) : le contrat, vide pour une
  variable libre. Tests : t143 (nouveau) ; 22 fichiers réécrits (notes par `note set`, conversions
  par `type cast`, `[type {T}…]` pour typer avant un paramètre non typé, `annotated` pour un relais)
  ; exemples proto_types.tcl, lambdas.tcl. Restent pour v18i : notes arborescentes complètes (`note
  get` regroupé, sous-arbre, héritage), `type eval`, `list.int` d'un `list.mm` (cast demandé).
* **v18g** (28 novembre) : `type match T VALEUR` → `auto` | `cast` | `mismatch` (`TypeMatchCmd`,
  tclTypes.c). Discussion avec l'utilisateur après Ashok : les commandes ignorent le type (EIAS,
  `incr` additionne des nombres) ; seuls les constructeurs de variables le consultent (set,
  argument, type cast) ; un script décide avec une requête. `same` écarté (c'est `type eq`) ; `type
  include` gardé pour l'introspection (deux types). Définition : `auto` = `TclTypedConform` réussit
  (le chemin de `set {T}x`), `cast` = sinon le chemin de `type cast` (TclAnnotPush + TclAnnotSettle)
  réussit, `mismatch` sinon ; état de l'interpréteur sauvé/restauré, résultats jetés. Le test croisé
  (t142, 280 cas) a révélé un écart : un argument `{even}x` refusait un `int` typé 4 et `type cast
  even $mm` répondait `unknown way` alors que `set {even}x` acceptait (TclTypedConformHint, v17u).
  Corrigé dans `TypeCastEx` : un type à prédicat (ou list.T à prédicat) accepte sans cast une valeur
  dont le type entre dans `predBase`, le prédicat vérifié. Observé, laissé : `list.int` d'un
  `list.mm` demande un cast (alors que `int` d'un `mm` est auto) ; un nom de variable substitué
  (`set $n …` avec n = `{int}x`) n'est pas annoté (voulu : l'annotation est syntaxique). **En
  attente** (gardé au chaud par l'utilisateur) : exiger le type source écrit pour une conversion par
  annotation, `{m}{mm}$a` (inventaire : 17 sites dans t49, t50, t67, t106, t111, 1 dans
  exemples/signatures/lambdas.tcl). **Idée suivante** : `type eval {…}`, portée lexicale, où
  `incr`/`append` vérifient leur opérande par `type match` et `expr` connaît les types (`mm + kg` en
  erreur) ; cas `cast` : erreur avec indice (à soumettre à Ashok).
* **v18f** (27 novembre) : les requêtes de type. Après la critique d'Ashok (EIAS, `incr` de mm par
  des kg, complexité ; ses premiers exemples venaient d'une version où un produit était un élément :
  `llength $P` vaut 2 en v18e) : discussion, l'utilisateur : « Tcl ne voit que la valeur ; c'est au
  programmeur dans le source de s'assurer que les types sont corrects » — les types sont des
  assertions qui refusent ; reste à faire la règle « refuser, jamais réinterpréter » (`{m}$a` contre
  `{m}$c` : une conversion doit écrire son type de départ). Fait : `type is T VALEUR`
  (`IsValueTest`, partagé avec `::tcl::unsupported::isvalue`) ; `type eq` refuse une valeur nue
  (`type eq mm kg` valait 1 : deux chaînes de même type vide) ; `type include` avec une valeur : le
  message renvoie à `type is`. t138 complété ; tests_tclsh (121) dans tous les modes (off : t120
  comme avant). Pas de patch du noyau.
* **v18e** (27 novembre) : finitions des sommes. `type variant $v` d'un littéral rend son nom
  (`auto`), `type variant $v auto` le choisit si la valeur est `auto` (sinon `the variant auto of M
  is the value "auto", not "5"`) ; `type def chaud temp/celsius` : `DefText` écrit `temp/celsius`
  (chaîne comprise) ; `type canonic` : dans une structure, une charge qui est une valeur d'une somme
  s'écrit avec la chaîne d'étiquettes (`{/some/celsius}1.0`, `{/m/some/fahrenheit}5.0`, un littéral
  `{/m/none}none`), `CanonContent` (`ownVariant`, une variante de même racine compte) ;
  `ParseLabels` relit `{/v/w}x` (la suite de la chaîne étiquette la charge, relue dans le type de la
  variante) : aller-retour exact, `type get` compris ; `is` : à gauche, une variable absente reste
  fausse, mais un texte qui est un type (`[type get $r] is T`) est une erreur `ISNAME`. t140
  complété, t137/t94 revus (littéraux) ; fuzz `fzvar` (aller-retour canonic des listes, `type
  variant`) : 0 écart ; tests_tclsh (121) dans tous les modes (off : t120 comme avant). Pas de patch
  du noyau (tclTypes.c seul).
* **v18d** (27 novembre) : tuple à gauche de `is`. Demande de l'utilisateur : `is` teste la valeur à
  droite d'une affectation par tuple ; si c'est ambigu (on écrit plutôt `Z is Complex = (a,b)`), une
  erreur. Fait : `((a,b) = $Z) is T` teste la valeur affectée (`IsLeftTupleAssign`, commande
  `::tcl::unsupported::isvalue valeur type` : type de la valeur inclus dans T, variante et charge
  pour S/v, ou valeur nue valide) ; `(a,b) = Z is T` (le tuple recevrait le booléen) : erreur à
  l'exécution, `ambiguous: (a,b) = Z is T assigns the result of "is" to the tuple; write ((a,b) =
  $Z) is T to test the value, or Z is T = (a,b) to declare Z`. t141 complété ;
  `noyau/is-tuple.patch` (nouveau, après `is-affectation.patch`). Première livraison v18d :
  `is-affectation.patch` avait été refait au lieu d'ajouter un patch, et `maj.sh` sur un arbre en
  v18c n'y reconnaissait plus rien (« CONFLIT types-binaires-set-annotation-locale.patch, déjà
  appliqués : 0 ») ; corrigé, `is-affectation.patch` est revenu à sa forme v18c. **Règle : un patch
  livré ne change plus ; une correction est un nouveau patch en fin de `ORDRE.txt`.** Vérifié par
  `maj.sh` sur des copies d'arbre en v18b et v18c (dry-run, puis application : `tclCompExpr.c`
  identique) ; tests_tclsh (121) dans tous les modes (off : t120 comme avant) ; valgrind propre.
* **v18c** (27 novembre) : `(r = valeur) is T`. Point de départ : un correspondant écrit `if {[set
  {result}r [openfile $fn]] is result/ok}` (une valeur à gauche de `is`) ; discussion : faire de
  `$x`/`[cmd]` une valeur devant `is` casserait l'accord avec la TIP 759 (à gauche de `=` et des
  autres opérateurs, un nom) ; retenu : une affectation entre parenthèses désigne sa variable, comme
  une lvalue de C++. `[type get $r] is …` ne marche pas (la chaîne est lue comme un nom : 0). Mise
  en œuvre (tclCompExpr.c, `noyau/is-affectation.patch`) : `AssignUnderIs` (l'affectation à gauche
  d'un `IS_TYPE`, à travers `OPEN_PAREN`/`NULL_FUNC`) ; affectation simple : `over 1`, `reverse 2`,
  `storeStk`, `pop` (le nom reste pour `is` ; pas de locale compilée directe, `storeStk` la trouve
  par son nom) ; déclaration `(r is T = v) is U` : `over 2`, `reverse 4`, `reverse 3` avant
  `declare`/`declareLocal`, puis `pop`. t141 ; tests_tclsh (121) en on, check, sans blocs, sans
  tuple, `TCL_TYPES_COMPACT=0` (off : t120 comme avant) ; valgrind propre.
* **v18b** (27 novembre) : la variante, un type. Discussion : une somme est une collection de types
  alternatifs ; validé : une variable `{S/v}x` n'accepte que v (A) ; `list.temp/celsius` =
  `list.(temp/celsius)`, la barre lie plus fort que le point (B) ; un littéral est une variante à
  valeur unique, au sens de `string(($ eq "litteral"))` (proposition de l'utilisateur), donc `type
  get` → `opt(int)/none`, `binop/"+"` (cité s'il n'est pas un nom). Mise en œuvre :
  `TclType.variantOf`, `variantIdx`, `variants` (cache) ; `TclTypeVariantOf` (une somme aux
  variantes de S, une seule permise, charge éventuellement restreinte S/v/w, internée par nom),
  `TclTypeMember` (chaînes : variante, variante de la charge, champ d'un produit),
  `TclTypeMemberIndex`, `TclTypeAppendMemberName` ; grammaire (tclTypeParse.c) : `MemberSpan` colle
  `/m…` au mot (aussi après des arguments : `opt(int)/some`), `TclCompileTypeTree` l'applique au
  type de l'opérande ; le pré-analyseur de `/` de la v18a retiré. Valeurs : annotées S/v
  (`TypeRefObj` : variante v) ; `TypeCastEx` : S/v → S (même valeur, variante v), S ou S/w → S/v
  (même variante : telle quelle ; autre : erreur implicite, règle `type convert` si écrit) ;
  `ValidateG` : S/v n'admet que v, et une valeur déjà annotée d'une somme de même racine donne sa
  variante (élément, argument) ; la charge d'une somme peut être une valeur annotée d'une autre
  somme (gardée pour la validation de la variante). Sommes imbriquées : `{/some}$t` (`BuildSum`,
  `TclTypedConformHint`, `TclAnnotSettle`), étiquettes en chaîne `{/some/celsius}5`
  (`LabelRestType`, `SettleLabelChain`, `TclAnnotLabelIndex` lit le premier membre),
  `TclNewAnnotated` d'un S/v/w annote la charge, `AsRootValue` ; `TclTypeComplete` normalise la
  charge d'une valeur annotée ; `type get` / `type canonic` écrivent la chaîne
  (`TclAppendPayloadChain`), `type parse` la relit ; `is` (`IsOpObjCmd`) vérifie variante et charge
  ; inclusion (`IncludesD`, `TypeIncludes`) par la restriction ; lappend et listes : la variante
  d'un élément est relue (`TclTypeSumRoot`). Messages : `value "5.0" is temp/fahrenheit, not
  temp/celsius`, `value "**" is not a binop/"+"`, noms des littéraux dans les règles. Sorties revues
  : littéraux (`M/auto`, `onoff/on`, `opt(rec)/none`, `pi/"3.14159"`), casts vers S/v
  (`{S110/d}2.0`), t94 (la somme imbriquée marche). t140 (type S/v, listes, inclusion, `is`,
  littéraux, imbriquées, chaînes) ; fuzz `fzvar.tcl` et `fzvar_proc.tcl` (sommes à deux et trois
  niveaux, littéraux, chaînes : construction, `type get`, canonic/parse, cast, `is`, listes,
  arguments, retours, variables du type entier ; global et compilé ; on, off, sans cases) : 0 écart
  ; fuzzers précédents identiques ; tests_tclsh (120) en on, check, sans blocs, sans tuple,
  `TCL_TYPES_COMPACT=0` (off : t120 comme avant).
* **v18a** (27 novembre) : la notation des membres. Discussion : une somme est une collection de
  types alternatifs, la variante deviendra un type et les membres s'enchaîneront
  (`list.temp/celsius`) ; séparateur : `.` (collisions avec la composition), `:` (espaces de noms),
  `~ @ ° #` écartés, **`/`** retenu ; l'étiquette suit (`set {temp}t {/celsius}50` ≡ `set
  {temp/celsius}t 50`). Mise en œuvre : `TclLabelIs` / `TclLabelIsOld` (tclTypes.h) remplacent le
  test du « : » final partout (tclAnnotObj.c : notes, `AnnotateCore`, `TclAnnotLabelOf`, réglage,
  `IsEphemeral`, `TclAnnotLabelIndex` ; tclTypedVar.c : constructeurs, champs inconnus ; tclTypes.c
  : arguments nommés, étiquette de retour, options `-command`, `ParseLabels`, `CanonContent` ;
  tclCompCmdsSZ.c : `set x {/v}…` compilé) ; `TclTypeParse` refuse `{nom:}` (`OLDLABEL`, « label
  {x:} is now written {/x} ») et, en tête (`TypeParseMain` derrière), lit `X/m` au premier niveau :
  `P/f` rend le type du champ, `S/v` une erreur `VARIANT` (lue par les annotations et constructeurs,
  qui découpent déjà), membre inconnu `UNKNOWN`, autre type `BADMEMBER` ; un échec sur `S.v`/`P.f`
  devient `OLDMEMBER` (« a variant of a type is now written with "/": S/v »). Les découpages `S.v`
  (classement des annotations, `ParseTypeOrVariant`, `type convert`, `type def`, `type cast`, `type
  include`, `type parse {S/v}`, type de retour, étiquettes qualifiées
  `ForeignFieldTag`/`ProductFieldTag`) passent à `/` ; `{P/f}x` reste une étiquette qualifiée
  (classée note, lue par le constructeur) ; sorties `type get`, `type canonic` (`{S/s}5`, `{/s}5`),
  messages. `TclAnnotCheckOldLabel` : une ancienne étiquette sur un retour (compilé ou non) est
  refusée au lieu d'une ambiguïté. `expr` : `x is S/v` (`IsOpObjCmd` : la variable vaut une valeur
  de S de variante v) ; lexeur de `is` (tclCompExpr.c) : noms, `.`, `/membre`, groupes alternés (`x
  is list(2).int` marchait mal). Nom de variante = nom de type permis (`typesDefiningNum` retiré).
  Les messages du code C (`_Static_assert … "point.x: offset"`) gardent le point du C. Tests :
  `{nom:}` → `{/nom}` et `S.v` → `S/v` (scripts, sorties, `layout/filebinary.tcl` : préfixe `$c/`),
  sorties revues (seul `.` → `/` change) ; t139 (étiquettes, membres, `is`, nom de variante = nom de
  type) ; tests_tclsh (119) en on, check, sans blocs, sans tuple, `TCL_TYPES_COMPACT=0` (off : t120
  comme avant) ; fuzzers adaptés, identiques. Documentation : MANUEL (section Membres), 764
  (Members), traductions, ANNOTATIONS, LISEZMOI, note de conception § 10. Deuxième étape à faire :
  la variante comme type interné, chaînes de membres, étiquette sur valeur typée (limite des sommes
  imbriquées).
* **v17z** (27 novembre) : la variante d'une somme devient une métadonnée (note
  `doc/CONCEPTION-sommes-num.md`, discutée et validée). `TclSumTagged` ne vaut plus (la valeur est
  la charge seule) ; `TclSumStrict` (une somme `,`, pas une union ni une somme binaire) et
  `TclSumLabeled` (somme ou union) disent les politiques. Déduction : une somme ne départage jamais
  par « la plus stricte » (essayée puis écartée : c'est la leçon v16n du texte enrichi, `"pas un
  bloc"` redevenait un paragraphe) ; une seule variante doit accepter la valeur, un littéral
  l'emporte, sinon `fits variants i and s of S: write {i:}5` ; la variante courante ne départage
  plus (rien de collant). Charge normalisée dans le type de sa variante (`TclTypeComplete`, désignée
  ou déduite ; `NormContent`). Projection : une somme se lit comme sa variante (`expr {$v*2}`, `type
  cast int $v`). `type canonic` écrit `{S.v}` quand la chaîne ne dit pas la variante, et
  `{v:}charge` pour un élément d'une structure ; `type parse` relit les deux (`ParseLabels`,
  `{S.v}`). Commandes : `type variant $v ?NAME?` (vide pour un littéral ; NAME : réétiqueter, rappel
  du cast si une règle existe), `type variant -of T ?NAME?`, `type literal -of T`, `type is
  {sum?}T`, `{enum?}T` (`ParseTypeOrVariant` lit `S.v`), `type eq A B` (les types seuls, par `type
  get`), `type include U T` (`TypeIncludes` : base ⊇ raffinement/nominal/prédicat, sommes par noms,
  covariance des listes et dicts, invariance de `var`, `double` ⊇ entiers de 53 bits au plus). `num`
  intégré (`::num`, union `{{int}int | {double}double}`, réservé ; exception au nom de variante =
  nom de type pour lui seul). Entier typé → `double` exact ou erreur (`IntDoubleExact`,
  `TclTypeIntToDoubleCheck` : cast, arguments, `set {double}x {int}N`, listes) ; `inexact`, nominal
  de `double`, pour arrondir. Corrections trouvées en route : `ScalarProductQuick` déballait un
  champ somme (perte de variante au retour d'une procédure) ; `FillDefaults` réécrivait un élément
  somme déjà typé (variante `var.T` perdue) ; codec binaire `opt` (`none` littéral,
  `layout/filebinary.tcl` lit la variante par `type variant`) ; fuites anciennes dans `type parse`
  avec notes, `type meta`, `PathWrite` d'une tranche à plusieurs valeurs. Limite connue : une somme
  directement dans la charge d'une somme ne garde que la variante extérieure. Exemples :
  `texte_enrichi` (bloc nu : erreur, comme voulu ; LISEZMOI), `tcllib_geometry/geometry.tcl` (num
  intégré). Tests : 25 sorties revues une à une (forme `variante charge` disparue), t94/t66
  réécrits, t137 (sommes, commandes, forme chaîne), t138 (`type eq`, `type include`, `num`,
  exactitude) ; tests_tclsh (118) en on, check, sans blocs, sans tuple, `TCL_TYPES_COMPACT=0` (off :
  t120 comme avant) ; fuzz `fzsomme.tcl` (listes, lset, chemins, procédures typées, produits, dicts,
  canonic/parse ; global et compilé) : variantes vérifiées, identique en on, off et sans cases ;
  fuzzers précédents identiques ; noyau (8 échecs httpProxy) ; valgrind propre sur les 135 tests.
* **v17y** (26 novembre) : voir la falaise. Discussion : trois falaises (corps non compilé ;
  éléments qui tombent un à un ; représentation et écriture) ; l'utilisateur choisit une option de
  `type map` pour un appel et une commande pour le relevé global. `type map -report varName …`
  (première option ; `TypeMapUser`, l'entrée de l'utilisateur, devant `TypeMapCmd`) : un
  dictionnaire rangé même en cas d'erreur, `elements`, `inputs` (`cells double(64) stride 16`,
  `objects`, `objects view stride N`), `body` (par composante : `compiled double|int|double int`, ou
  `expr: not compiled near "…"`, `expr: variable "k" is not a number`), `pass` (`single`,
  `per-component`, `tuple by expr`, `column`, `fold`, `reduce`), `blocks`/`elementwise`/`expr`
  (évaluations, une par élément et par composante), `write` (`direct`, `direct (copied first)`,
  `columns into cells|objects`, `set …`), `why` (la première raison d'un retrait : `single pass:
  element 3 is not a double in every input`, `direct write: target: overlapping columns`, `element
  3: x = "abc" is not a number, by expr`…). `::tcl::unsupported::mapreport on|off|clear|get` : par
  interpréteur (donnée associée `tclMapReport`), un dictionnaire lieu → statistiques (lieu par `info
  frame` du cadre appelant : procédure et ligne, ou fichier:ligne) pour `type map` et les
  `foreach`/`lmap` candidats du registre, avec les refus (`declined: short lists`, `…not in the
  compiled subset`, `…the accumulator does not exist`, `incr: …not an integer`, `an element errs…`).
  Mise en œuvre : `MapRep` (donnée de thread `mapRepKey` : relevé courant et profondeur ; un appel
  imbriqué, par expr, n'écrit pas dans celui de l'appelant), `CurRep`, `RepBody`, `RepWhy` ; `MBAD`
  garde la position où le lecteur du sous-ensemble s'arrête (`MProg.badAt` ; le nom d'une fonction
  inconnue, le `$` de `$::x`) ; `TypeMapCore` compte blocs, éléments un à un et expr, et la raison
  du premier élément envoyé à expr ; `MapTupleFast` note ses retraits (`MTF_FAIL`) ;
  `TclTypePathCellsBegin` rend sa raison et si la cible a été copiée ; `VecTypeMapRun` ses refus ;
  `mapLogAny` évite la recherche de la donnée de l'interpréteur quand aucun relevé global ne tourne
  (un petit `type map` : 1,93 → 1,91 µs, inchangé). Limite : une boucle compilée en ligne dont
  l'expression sort du sous-ensemble est une boucle ordinaire dès la compilation, non relevée. t136
  (relancé sans les interrupteurs `TCL_TYPE_*` s'ils sont posés) ; tests_tclsh (116) en on, check,
  sans blocs, sans tuple, `TCL_TYPES_COMPACT=0` (off : t120 comme avant) ; fuzzers identiques, aussi
  avec le relevé global allumé ; noyau complet (8 échecs httpProxy) ; valgrind propre.
* **v17x** (26 novembre) : un tuple en une passe. Avant, `MapTupleSplit` découpait `(A, B …)` et
  chaque composante refaisait une `type map` entière (rassemblement des colonnes, gestion des blocs,
  colonne intermédiaire). `MapTupleFast` (tclTypes.c) : les paires dépliées une variable par colonne
  (cases de flottants, listes d'objets, vues), les K composantes compilées (`MExpr`, `MDType` = 1,
  `MDCompile`), chacune avec ses colonnes pointant vers les tampons communs (le dernier nom
  l'emporte) et ses valeurs fixes (des flottants) ; par bloc : `TypeMapGather` une fois, puis K
  `MDRunBlock` écrivant directement dans K colonnes `list.double` en cases ; un élément marqué
  (entier, texte, résultat non fini), une liste de longueur différente, n < 2 : rien n'est changé et
  le découpage habituel décide (mêmes résultats, mêmes messages) ; les variables gardent le dernier
  élément, comme lmap. Appelé par `TypeMapTyped` (produit annoté), `TypeMapIn` (tuple sans
  annotation) et `TypeMapPlain` (K = 1 : une colonne de flottants, sans le tableau `num` ni la
  recopie finale). `TCL_TYPE_NOTUPLE=1` désactive (comparaisons). Mesures, 100 000 sommets : une
  colonne 340 → 125 µs, tuple typé de deux 660 → 240, `-in` translation 800 → 400, rotation 980 →
  515 ; géométrie : 8 ×33 → ×40, 9 ×43 (le C), 10 ×44 → ×64 (les transformations `-in` en place
  devancent leurs versions C, qui rendent une liste neuve). Fuzz `fztup.tcl` (K de 1 à 4, cases
  double et double(32), objets, entiers et textes mêlés, valeurs fixes texte/1e300, divisions, sqrt,
  formes annotées, `-in` sur cases, objets et list.int) contre `TCL_TYPE_NOTUPLE=1` : identique sur
  40 × 400 cas ; fzin, fzvec2, fzcomp, fzint, fzsum, fztyp, fzwin, fzblk, fzfill identiques ;
  tests_tclsh (115) en on, sans blocs, `TCL_TYPES_COMPACT=0` ; noyau complet 51 095 (8 échecs
  httpProxy/cmdAH-24.9, comme avant) ; valgrind propre. t135. Puis `-in` écrit bloc par bloc :
  `TclTypePathCellsBegin`/`End` (tclTypePath.c) préparent des cases neuves de la cible (doubles de 8
  octets, liste typée sans trace), non remplies quand le chemin couvre chaque case une fois, sinon
  copiées (seulement si la liste est partagée ; colonnes disjointes exigées : même pas, débuts
  distincts dans un pas, sinon l'ordre des écritures compterait), installées seulement à la fin
  (`End(…, 0)` : rien n'a changé) ; `MapTupleFast` (paramètres `sinkName`, `sinkPath`) pose d'abord
  les variables de boucle (`MapSetLastVars`), puis écrit chaque bloc à son pas ; `TypeMapIn`
  l'appelle pour un corps sans annotation, ou annoté de doubles seulement (K = 1 compris).
  `TypeMapGather` lit une fenêtre de doubles par une boucle typée. Fuite corrigée dans
  `ObjColumnsWrite` (v17w) : des colonnes qui se recouvrent (`L((0,1)::1)`) réécrivaient une case
  sans libérer l'objet neuf qu'elle tenait (`OBJCOL_DROP`). Fuzz `fzin2.tcl` (cases double et
  double(32), list.double d'objets ; fenêtres pleines, partielles, recouvrantes, inversées, à borne
  ; partagée ou non ; annotations ; erreurs) contre `TCL_TYPE_NOTUPLE=1` : identique sur 40 × 300
  cas. Mesures, 100 000 sommets : `-in` translation 400 → 290 µs, rotation 515 → 365 (v17w : 800 et
  980) ; géométrie 8 ×43–47 (autant que le C, ×43–47), 10 ×59–64. Contrôles refaits : tests_tclsh
  (115) ; noyau complet (8 échecs httpProxy) ; fuzzers ; valgrind propre.
* **v17w** (26 novembre) : `type map -in VAR(CHEMIN) varList ?varList liste ...? corps`, calcul et
  écriture sur place. Discussion : écriture fusionnée plutôt que reconnue ; `type edit` proposé par
  l'utilisateur, puis, `ledit` existant en Tcl 9 (plage remplacée par des valeurs données, longueur
  variable), option de `type map` (`-in`, comme `switch -matchvar` : une option suivie d'un nom de
  variable ; la cible fournit la première liste) ; typé : le type de sortie est celui de la cible,
  une annotation du corps n'est qu'une déclaration vérifiée une fois (doit entrer), signatures
  d'entrée inchangées. Mise en œuvre (`TypeMapIn`, tclTypes.c) : lecture du chemin, colonnes
  calculées par `type map` (un tuple sans annotation : une composante à la fois), puis écriture :
  `TclTypePathWriteCellColumns` (tclTypePath.c) pour des éléments sans autre règle qu'un nombre
  (`MapInPlainCells`) : en cases, copie privée si partagée (`TclCompactCloneEx`, sans remplissage
  quand le chemin couvre chaque case), écritures à pas (8 octets : boucle typée) ; en objets
  (`ObjColumnsWrite`), une liste neuve ; sinon `::set VAR(CHEMIN) col…` (contenu nu : validation,
  prédicats). Aussi : `NewCompactBuf` ne remet plus à zéro un tampon de scalaires (tout est écrit) ;
  `TypeMapCore` ne fait plus tourner le programme entier sur un bloc sans élément entier (aire 0,97
  → 0,6 ms). Géométrie (100 000 sommets) : 8 ×24 → ×33, 9 ×46 → ×45, 10 ×34 → ×44, 7 ×4,1 → ×4,4 ;
  `Vide` retiré de `vectorise.tcl`. Fuzz `fzin.tcl` (cases, objets, int(s,32), tranches, fenêtres,
  listes ajoutées, erreurs) contre le calcul puis l'écriture par le chemin : 0 écart ; ops off
  identique ; valgrind propre. t134.
* **v17v** (26 novembre) : exemple géométrie remesuré. `vectorise.tcl` : `Vide` d'une `polylinec`
  par `type repeat -into polylinec N 0.0` (0,65 → 0,07 ms à 100 000 sommets) ; `type map
  -sum|-min|-max {v} L {($v)}` sur une liste en cases : la liste elle-même passée à
  `TypeMapSum`/`TypeMapMinMax`, sans la recopier (`bboxV` 1,6 → 0,4 ms). Comparaison (100 000
  sommets) : variante 8 (tout typé, vectorisé, cases) ×20 → ×24, 9 (C, cases) ×41 → ×46, 10 ×29 →
  ×34 ; Tcl nu et Tcl typé élément par élément inchangés (les corps de tcllib ne sont pas de forme
  vectorisable). `COMPARAISON.md`, `MANUEL.md` mis à jour.
* **v17u** (26 novembre) : types restreints par un prédicat, `T((expression))`, `$` seul = la valeur
  (`type def pair int(($%2==0))`, `int(u,8,($%2==0))`, `string(($ ne ""))`). Discussion : lacune du
  modèle (les raffinements ne restreignaient que la représentation) ; syntaxe proposée par
  l'utilisateur (le prédicat dans les parenthèses du type, comme `int(u,8)` ; `$` seul comme `$len`
  du niveau 2) ; pureté : d'abord exigée, puis, sur la remarque de l'utilisateur (les défauts
  `[script]` s'exécutent une fois à la création), sémantique de **visa** : évalué à l'entrée, peut
  lire un état qui varie (variables qualifiées, commandes), ne doit rien modifier (contrat, comme
  `assert` : non évalué en mode off) ; un `{int}` typé entre sans cast si le prédicat est vrai ; une
  valeur déjà du type n'est pas revérifiée. Registre des commandes brutes de TIP 759 : liste fixe du
  lecteur (`ParseLexeme`), sans propriété de pureté ; une commande brute s'arrête au premier
  opérateur d'expr. Mise en œuvre : `TclType` gagne `pred`, `predBase`, `predInterp`, `predProg` ;
  `TclTypesPredType` (tclTypeGeneric.c, interné sous `int(($%2==0))` / `int(u,8,(…))`) ;
  `SplitPredicate` dans `OT_TYPEARGS` (tclTypeParse.c), base : un type, une famille sans argument,
  ou `int`/`double`/`string` avec leur représentation ; `ValidateG` valide la base puis `PredCheck`
  ; forme numérique (`PredNumOf` : le sous-ensemble de type map, `$` → `$__v`, `$::nom` → `$__gK`
  lus à l'instant), sinon `Tcl_ExprBooleanObj` sur le texte où la valeur est écrite en littéral
  (`PredQuote`), état de l'interpréteur sauvé ; `TclTypeAssignable` refuse un type à prédicat (sauf
  lui-même) ; `TclTypedConformHint` : un T typé (et list.T) entre dans T((…)) après vérification ;
  `TclTypePredTrust` (donnée de thread) : pas de revérification pendant la recopie d'une valeur déjà
  du type ; chemins rapides fermés (`QuickScalarOk`, `DeclareTypedTp`) ; `CopyInto` transmet le
  prédicat (`type def`). Message `value "3" is not of type pair: ($%2==0) is false`, `TCL TYPE
  PRED`. Coût : `type cast` d'une liste d'un million d'entiers 14 → 45 ms (prédicat numérique), 170
  ms avec `$::max`. Limite : pas de prédicat sur une liste entière (`list((…))`). t133 ;
  tests_tclsh, noyau complet (8 échecs httpProxy), fuzzers, valgrind propres.
* **v17t** (26 novembre) : remplir une tranche d'une liste en cases d'une même valeur (`set
  s(a:b:pas) 0`) écrivait élément par élément (`TclCompactWriteScalar` : vérification, codage,
  conversion en grand entier à chaque case) ; maintenant le premier élément est écrit, puis sa case
  recopiée (`TclCompactFillFrom`, tclAnnotObj.c, appelé par `RangePathWrite`). Crible d'Ératosthène,
  N = 10⁶, créer/cribler/compter : octets en cases + tranches 4/99/3 → 4/2,2/2,7 ms, total 9 ms
  (liste ordinaire + lset : 0,4/140/5 = 146 ms, ×16 ; list.int + tranches 4/22/5 = 32 ms). Fuzz
  `fzfill.tcl` (tranches de o8, int(s,32), double ; bornes hors liste, pas, valeurs refusées) contre
  la même écriture sur une liste typée ordinaire : 0 écart ; valgrind propre. `type repeat T N
  ?valeur?` → `list.T`, et `type repeat -into L N ?valeur?` → type L (`TypeRepeatCmd`, tclTypes.c ;
  `TclCompactRepeat`, tclAnnotObj.c). Discussion : d'abord `type repeat L N` (le type de la liste,
  pour le nominal et `-compact`) ; puis, l'utilisateur : toujours en cases (comme les résultats de
  `type map`, `norm` = 1 hors `-compact`), le type nominal n'apportant rien au crible ; forme
  élément comme `lrepeat`, l'option pour un type de liste nommé (`-alias` écarté : définirait un
  type en effet de bord ; `-as`, `-in`, `-within` écartés ; `-into`) ; sans `-into` le premier
  argument est toujours l'élément (`type repeat list.int 3 {1 2}` → list<list<int>>) ; valeur par
  défaut le zéro de l'élément (refuse « x », accepte 0 ; 0.0 si 0.5 passe), demandée sinon ;
  longueur fixe de L vérifiée ; en cases : codée une fois, recopie par blocs, 0,1 ms pour un million
  d'octets ; en objets : la même valeur partagée, prise telle quelle (élément nu). `NormElems` saute
  un élément identique au précédent (`type repeat list.int` 9,6 → 4,2 ms). Message des
  sous-commandes : `repeat` (t28, t93). t131. Comptage : `s + $v` (cumul découpé en entiers,
  `eSumSlot`) sur une colonne d'entiers en cases de 8, 16 ou 32 bits (une variable dans sa liste) :
  somme directe des n-1 premiers (`MapCellSum`, MD_VECTORIZE), le dernier par le chemin général ;
  sûr quand aucune somme partielle ne peut dépasser 64 bits (non signés ; signés : |s| < 2^62, n <
  2^30), sinon par blocs ; `foreach v $s {incr c $v}` sur un million d'octets 2,8 → 0,1–0,2 ms. Fuzz
  `fzsum.tcl` (7 dispositions, bornes, s près de 2^63, 1.5, abc ; incr, (c = …), set+expr, type map
  -fold) : 0 écart. t132. Crible : 2,5–3 ms au total (créer 0,0, cribler 2,3, compter 0,2), C 1,5,
  NumPy 1,4–1,9, Node Uint8Array 4,4–4,7, Python bytearray 4,7–6,0. Création : `TclCompactFrom` code
  un élément puis remplit la suite du même objet d'un bloc (memset pour un octet, recopies qui
  doublent sinon) ; `type cast octets [lrepeat 1000000 1]` 4,5 → 2,4–2,9 ms (reste : faire,
  parcourir et libérer la liste de `lrepeat` ; une création directe demanderait une syntaxe, à
  discuter). Exemple `exemples/crible/` : `crible.tcl` (trois représentations), `autres/` (C,
  JavaScript, Python, PHP, Ruby, Perl), `comparer.sh`, `COMPARAISON.md` : octets en cases 8 ms au
  total, entre Python bytearray (4,7) et JavaScript Array (19), C 1,5, NumPy 1,4, Python en boucle
  59, Tcl nu 125–180.
* **v17s** (24 novembre) : trois étapes. (1) Construction : `ValidateG` (TCLT_LIST) saute un élément
  identique au précédent, `TclCompactFrom` recopie la case précédente (memcpy) : `type cast octets
  [lrepeat 1000000 1]` 38 → 4,5 ms, `set {octets}s {*}…` 44 → 10,8 ms. (2) Blocs entiers : programme
  entier (`MIType`, `MICompile`, `MIOp` avec dépassement par `__builtin_*_overflow`, `MIRunBlock`),
  colonnes entières rassemblées avec les flottantes (`TypeMapGather` : `icols`, `ibad`), découpage
  du cumul en entiers (`intSplit`) ; `-sum` d'entiers en cases ; `-sum`/`-min`/`-max` reçoivent les
  entiers en cases de 64 bits (`list.int(s,64)` interne, `MapFold` à nom NULL = « cases »,
  `cellsOut`) ; un résultat `list.int` d'objets partage les petits entiers (-256..1023,
  `MAP_SMALL_*`) et une valeur répétée. `incr s ?E?` reconnu par le registre (`VecIncrForm` : E
  entier écrit, `$v`, `[expr {…}]`) : `($s + E)` en cumul, s entier au départ, résultat entier
  vérifié (`VecIsInt`), sinon la boucle ordinaire (l'erreur d'incr). (3) Niveau compilation : patch
  noyau `boucles-vectorisables-compilees.patch` (`CompileEachloopCmd`, tclCompCmds.c) : corps
  littéral de forme vectorisable (`TclVecCompilable`), une variable par liste en mot simple →
  `::tcl::unsupported::vecloop isLmap v1 L1 … body` avant le bytecode ordinaire ; rend `{1
  résultat}` ou `{0 L1 …}` (listes déjà évaluées, la boucle ordinaire les reprend : `INST_OVER` +
  `INST_LIST_INDEX_IMM`) ; sauts `JUMP_TRUE4`/`JUMP4` posés à la main. `VecTypeMap` copie les listes
  de variables (`Tcl_DuplicateObj`) : le mot peut être l'objet-nom d'une locale compilée, dont la
  recherche de variable efface la représentation interne (tclVar.c [80304238ac]), ses éléments
  disparaissaient (panique « UpdateStringProc … localVarName »). Mesures, un million, en procédure :
  `foreach v $s {incr c $v}` (octets) 34 → 2,5 ms ; `{(c=$c+$v)}` 44 → 2,4 ; `lmap v $s {($v*2)}` 73
  → 19 ; produit scalaire `set d [expr {$d + $u*$v}]` (listes ordinaires) 84 → 10 ; boucle de 3
  éléments 0,64 µs, inchangée ; `type map -sum` sur octets 40 → 4,7 ms ; `type map {v} $s {($v)}` 23
  → 12 ms (list.int d'objets ; `list.int(s,64)` en cases donnerait ≈ 2 ms mais changerait `type get`
  : à décider). **Bogue du noyau trouvé** (aussi dans core-9-0-branch et main) : `incr x` / `incr x
  40` compilé (INST_INCR_SCALAR1_IMM, pas immédiat) déborde sans passer en grand entier (`set s
  9223372036854775800; incr s 40` en procédure → -9223372036854775776 ; non compilé :
  9223372036854775840) ; la voie vectorisée donne le bon résultat, le fuzz évite ce cas. Tests : 79
  de tests_tclsh (on, check, sans blocs) ; noyau complet 51 095, 8 échecs d'environnement
  (httpProxy, cmdAH-24.9) ; fuzz `fzcomp.tcl` (procédures, corps littéraux, incr, grands entiers) et
  `fzint.tcl` (-sum/-min/-max d'entiers, dépassements, contre `tcl::mathop`/`mathfunc`) contre
  `TCL_TYPE_NOVECLOOP=1` : identiques ; valgrind propre. t130.
* **v17r** (24 novembre) : registre des boucles vectorisables (`TclVecRegister`, `TclVecEachloop`,
  tclTypes.h) consulté au début de `EachloopCmd` (patch noyau `boucles-vectorisables.patch`,
  tclCmdAH.c). Entrée intégrée `VecTypeMap` sur le moteur de type map : corps `(E)`, `expr {E}`
  (lmap), `(s = E)`, `set s [expr {E}]` (foreach → -fold) (`VecBodyForm`), expression pure
  (`MapExprPure`), `expr`/`set` intégrés (`VecBuiltin`), une variable par liste sans
  trace/type/tableau (`VecPlainVar`), longueurs égales, n ≥ 16, s existante ; en cas d'erreur, la
  boucle ordinaire refaite (s remis) : message et errorInfo identiques ; lmap rend le contenu sans
  annotation. Constat TIP 759 (dans cet arbre) : `(s = E)` ne normalise pas un opérande rendu tel
  quel (`(s = $u)`, `?:` → `1e308`, alors que `(E)` et expr donnent `1e+308`) : ces corps sont
  refusés (`MFresh`). Mesures (corps par variable, donc la commande) : 2–9 ns par élément contre 1–3
  µs ; compilé en ligne (70–77 ns) inchangé : niveau compilation à faire (la procédure de
  compilation de foreach/lmap). Tests Tcl foreach/lmap/for/var/trace : 708, 0 échec. Fuzz
  `fzvec.tcl` (résultat, message, errorInfo, variables ; traces, longueurs différentes, cases)
  contre `TCL_TYPE_NOVECLOOP=1` : identique, et en check et off. t129.
* **v17q** (24 novembre) : `type map -fold {s init}` (`MapFold`, passé à
  `TypeMapList`/`TypeMapCore`) : s relu à chaque élément (`fSlot`, hors de la lecture unique),
  `fNum`/`fObj` (objet d'expr gardé tel quel), variable s posée avant chaque repli expr et à la fin.
  Découpage (`split`) : sommet binaire (+ - * / ** pow atan2 fmod hypot), un côté A ne lit que s et
  des valeurs fixes, l'autre E pas s (`MMarkSlots`) ; E par blocs (`MDRunBlock` sur `dE`),
  combinaison `MDCombine` élément par élément ; boucle serrée pour A = s ou c*s et ⊕ = + - *. Exact
  au bit près (même ordre). Mesures, un million : produit scalaire 2,8 ns en cases, 12,6 en objets ;
  lissage 3,1 / 11,8 ; `?:` (pas découpé) 25 ; boucle foreach+expr 80. Fuzz `fzfold.tcl` contre la
  boucle (résultat, message, s final ; entiers, textes, Inf, cases) : 0 écart en on, check, off,
  sans blocs. t128. C'est le moteur d'une compréhension `s = 0; u @ $U, v @ $V : (s = $s + $u*$v)`
  de la TIP 759 (parseur à faire dans tcl-9-0-expr-cmd). Reste : `?:` et `max(s, e)` découpés
  (combinaison par sélection).
* **v17p** (24 novembre) : `type map` typé (`TypeMapTyped`, devant `TypeMapPlain` = l'ancien
  `TypeMapCmd`) : signature d'entrée en produit (`MapSpecTyped` : un `;`, ou `{T}nom` collé ; `{x}
  {y}` reste une liste de noms), colonnes rangées une fois par `MapColumnAs` (`TclTypedConform` sur
  `list.T`, telles quelles si déjà du type) ; corps annoté `{T}{(…)}` (`MapBodyType` : annotation
  brute résolue par `TclTypeParse`) : scalaire → `list.T` (ou `T` avec -sum…), produit en ligne →
  une colonne par champ, produit nommé → `list.T` ; tuple découpé par `MapTupleSplit`, une passe par
  composante (sinon le corps entier par expr, tuples transposés) ; `{T}{}` projection par les noms.
  Mesures : même coût que les `type map` séparés (rotation, cases 2,1 ms, objets 17–18 ms à 100 000
  sommets) ; une passe unique (rassembler une fois, K programmes par bloc) reste à faire.
  `vectorise.tcl` : translateV et rotateV en un `type map` typé chacun. Fuzz `fztyp.tcl` (forme
  typée = forme nue, colonne par colonne) : 0 écart ; t127 identique en on, check, off, sans blocs ;
  valgrind propre. Constat (antérieur) : une liste `double` garde un entier venu d'un calcul (`2`,
  pas `2.0`) par `TclTypedConform` (procédure, `type cast`, `set {*}`). Décidé, pas fait : noyaux C
  nommés (`cproc::map`, même signature), `-with` (valeurs fixes typées), `{point}p` (une variable
  produit, `$p(x)`).
* **v17o** (24 novembre) : la piste suivie, fenêtres `$L((d0,d1,...):fin:pas)` (une colonne par
  début, même pas, fenêtres complètes ; `IndexStep.wstarts/wbound/wj`, `RangeSpec`, `ApplyRange` ;
  voie rapide `RangeTextParse` + `RangeColumn` dans `ScalarRangeRead`) ; vues d'objets `objViewType`
  (`TclObjViewNew`, `TclObjViewInfo` : base tenue par `TclListObjCopy`, stockage partagé, O(1)),
  lues par `type map` dans leur base (`MapPair.estride`) ; écriture de colonnes sur place
  `ColumnsPathWrite` (objets ou cases, `num` compris ; tout ou rien ; nombre < 2 : le général)
  depuis `set L(chemin) v` compilé et `set L(chemin) a b ...` ; `set {T}x $v` avec v déjà de type T
  (réglée, sans notes) : telle quelle (avant : dépliée et revérifiée, 40 ms pour 200 000 éléments) ;
  création rapide `set {list.num}L {*}…` ; index entièrement substitué : les voies rapides laissent
  la main au chemin général (`SpansHideSyntax` : `$L($s)`, s = « 1:3 », est un nom, comme en mode
  off — les tranches rapides de v17m le relisaient comme une tranche). `vectorise.tcl` en fenêtres :
  double, 100 000 sommets, aire ×5,9, longueur ×7,1, translation ×2,8, rotation ×3,9, boîte ×3,2 ;
  num ×4,6, ×4,0, ×2,0, ×1,9, ×2,4 (avant : ×1,2–2 en aire, translation et rotation < 1). `e2e.tcl`
  en objets : 237 → 73 ms (100 000), 0,95 → 0,33 ms (1 000) ; en cases 6,8–8,6 ms. Fuzz `fzwin.tcl`
  (tranches, fenêtres, écritures, type map, 5 types de listes) identique en on, off, check et sans
  vues ; valgrind propre. t126.
  Puis `exemples/tcllib_geometry/COMPARAISON.md` + `comparaison.tcl` + `geomcells.c` : la chaîne en
  dix variantes, chacune dans son processus (meilleur de trois) ; 100 000 sommets, par rapport au
  Tcl nu de tcllib : Tcl nu + C ×6, typé scintillant Tcl ×0,5, vectorisé ×3,3, C (signatures en
  cases) ×20, tout typé Tcl ×0,5, vectorisé objets ×3,5, vectorisé cases ×20, C cases ×41, vectorisé
  + C cases ×29. `geomcells.c` : translate et rotate de cases en cases (Tcl_AnnotatedGetCells /
  CreateCells) ; geom.c inchangé.
* **v17n** (24 novembre) : `type map` par blocs, le « résumé » le temps d'une opération : quand le
  programme ne calcule qu'en flottants, les colonnes d'un bloc de 256 éléments sont rassemblées dans
  de petits tableaux (`TypeMapGather` : cases, vues, objets, listes à plusieurs variables), chaque
  instruction s'applique au bloc entier (`MDRunBlock`, boucles vectorisées, contrôle des non-finis
  différé après `+ - *`), les éléments marqués repassent un par un par le chemin d'avant. Résultats
  identiques à `expr` (fuzz `fzblk.tcl`, 12 graines, et `TCL_TYPE_NOBLOCK=1` pour comparer).
  `tmd.tcl` : 10 000–100 000 éléments, cases 29–32 → 3–5 ns, objets 38 → 9–10 ns ; un million, 7–8
  et 17–20 ns. `e2e.tcl` (polylinec en cases) : 100 000 sommets 33 → 6,8 ms, 1 000 sommets 352 → 89
  µs. Et `$P(a:b:c)` hors procédure (chemin non compilé) passe par les mêmes lectures directes que
  le chemin compilé : 9,7 → 1,6 ms pour une tranche de 100 000. Constat : en objets, `type map`
  n'est plus le poste principal (1,1 ms sur 8 pour `areaPolygonV`, 100 000 sommets) ; restent la
  liaison `{polygon}pg` d'une liste ordinaire (1,9 ms en double, 5,8 en num) et les tranches d'une
  liste d'objets (≈ 14 ns par élément : chaque élément est compté à la création et décompté à la
  libération). t125.
* **v17m** (23 novembre) : tranches à pas `début:fin:pas`, à la Python (la fin reste incluse ;
  parties omises `:fin`, `début:`, `::pas` ; bornes ramenées dans le conteneur en gardant
  l'alignement ; pas négatif). Liste : `$L(0:end:2)`, `$L(::-1)` ; écriture d'une tranche (avec ou
  sans pas) : une valeur par élément ou une pour tous, la longueur ne change pas (`set L(1::2) 0`,
  `set L(::4) 7 8`). Bitarray : `$b(0:6:2)` recueille les bits en un `bitarray(4)` du même ordre ;
  `set b(i::p) 1` met tous les bits choisis (0/1 pour tous, liste de bits, ou bitarray de même
  largeur comme motif). Sur place pour une liste compacte ou un grand bitarray tenu par la seule
  variable (`RangePathWrite`, `TclBitsFillStride`). Crible, N = 1 000 000 : 5 ms en bitarray à une
  tranche par premier (liste ordinaire 260 ms, bitarray bit à bit 610–700 ms) ; octets compacts :
  108 ms de crible, le reste est la création et le comptage. t118. Puis `foreach`/`lmap` sur une
  liste en cases d'éléments scalaires : la boucle lit les cases (liste abstraite) au lieu de faire,
  au premier passage, la liste d'un objet par élément gardée à côté des cases ; l'élément est écrit
  dans la valeur que la variable de boucle est seule à tenir (ni partagée, ni sous contrat, ni
  tracée), sinon un objet neuf (`TclCompactIndexInto`, patch `foreach-cases-sur-place.patch`). Un
  million d'octets : premier passage 172 → 50 ms, passages suivants 43–50 ms (liste ordinaire 27
  ms), plus de copie en objets. Et `FindRule` ne forme plus de clé quand aucune règle `type convert`
  n'existe : `set {octets}s {*}…` d'un million de valeurs 450 → 230 ms. Enfin, `set L(a:b:c) v` sur
  une `list.int`/`list.double` ordinaire tenue par la seule variable s'écrit aussi sur place (avant
  : la liste revalidée en entier à chaque tranche, 13 s pour le crible ; après 108 ms de crible).
  Crible, N = 10⁶, créer/cribler/compter : liste ordinaire + lset 1/158/32 ms ; typée + lset
  222/358/41 ; typée + tranche 217/108/30 ; compacte + lset 270/493/41 ; compacte + tranche
  233/107/44. Puis la création rapide : `set {list.T}L {*}$valeurs` (T entier, flottant ou chaîne,
  nominal compris, valeurs nues, aucune règle `type convert` pour T ni pour la liste) vérifie la
  liste d'un coup comme `type cast`, au lieu d'un passage par valeur (`TclTypeHasBareRule`) ; mêmes
  résultats et mêmes messages (0x10, " 5", 256 dans int(u,8), 2.5, list(1:2)…). Un million de
  valeurs : 220–270 → 55–60 ms. Crible, créer/cribler/compter : ordinaire + lset 1/162/31 ; typée +
  tranche 59/22/29 (111 ms) ; compacte + tranche 59/106/43 (211 ms). Étude de l'« objet abstrait »
  (valeur typée sans Tcl_Obj de contenu) : le second objet ne coûte qu'environ 25 ns sur des écarts
  de 100 à 1 000 ns ; les vrais postes relevés : `NormContent` refaisait le texte de chaque double
  lu d'un texte (Tcl_PrintDouble, 13 % d'un appel `{double}a`) — corrigé (`CanonDoubleText`,
  `CanonIntText` : texte sûrement canonique reconnu sans le refaire ; 20 millions de textes
  aléatoires, aucun faux) : `lindex` d'une list.double 274 → 179 ns, puis 112 ns : l'élément nu
  d'une liste de scalaires simples est enveloppé tout de suite (`AnnotListIndex`), au lieu de passer
  par la vue, trois résolutions du type de la liste, deux lectures de l'élément et une vérification
  (les unions de nombres gardent l'ancien chemin, pour leur variante) ; restent les piles
  d'annotations en listes Tcl (`{double}[expr]` 1,2 µs, `TclFreeObj` 27 %), `Tcl_GetThreadData` (≈
  17 appels par affectation typée), les chemins calculés relus à chaque tour (`$P($i.x)` 0,75 µs).
  L'objet abstrait est gardé pour la mémoire (≈ 48 octets par scalaire typé) et le C (struct sans
  copie). t119.
* **v17m, suite** : opérations spécialisées (doc/CONCEPTION-ops.md) : `TclTypeOps`/`TclTypeSpec`,
  registre par interpréteur avec fonction match et priorité, `type ops T`, `TCL_TYPE_OPS=off|check`
  ; intégrées `list-scalar`, `list-product` ; bytecode `$P($i.champ)` sans former l'index (patch
  `champ-indexe-specialise.patch`) 432 → 186 ns ; `{double}x`/`{int}x` reçoivent `[expr]` sur place
  204 → 94 ns ; entrée externe simplifiée `tclTypesOps.h` (assoc data `tclTypesOps`), exemple
  `exemples/ops/`. Message des sous-commandes de `type` : `ops` ajouté (t93, t28). t120.
* **v17m, fin** : `type map VARS LISTE ?VARS LISTE ...? {(EXPR)}` (doc/CONCEPTION-ops.md) :
  expression compilée en programme numérique évalué en C, repli exact par `expr` élément par élément
  ; {x y z} prend trois colonnes ; résultat `list.double`/`list.int` en cases ; 25–40 ns par élément
  contre 125–155 avec `lmap`. `$P(*.champ)`, `$P(*.(f,g))` sur liste en cases de produits : colonnes
  copiées d'un coup (1 800 → 2–17 ns par élément ; la liste ordinaire de produits reste lente, 1,8
  µs). Sous-commande `map` dans le message (t93, t28). t121.
* **v17m, géométrie** : `exemples/tcllib_geometry/vectorise.tcl` (aire, longueur, translation,
  rotation, bbox par tranches à pas et `type map`). Gains en coordonnées double : ×1,8–2,9 à 1 000
  sommets, ×1,5–3,4 à 100 000 ; en `num` (int | double, tcllib) ×1,1–2,2. Ajouts : `type map -sum` ;
  lecture d'une tranche `L(a:b:c)` d'une liste de scalaires ou d'unions de nombres sans envelopper
  chaque élément (≈ 250 → 15–25 ns par élément) ; écriture d'une tranche avec une liste typée du
  type des éléments sans revérifier chacun ; correction d'un plantage (`set L(::2) $listeTypée` :
  conformité testée sans interpréteur). Limites relevées : la liaison `{polygon}pg` d'une liste
  ordinaire (2 ms pour 100 000 sommets, à chaque appel), et une liste de Tcl_Obj (un objet par
  nombre, éparpillés) qui borne tranches et `type map` à 15–25 ns par élément ; la forme en cases y
  gagnerait, mais `polyline` n'est pas `{-compact}`. t121 complété.
* **v17m, formes** : `type def T DÉF {-compact}F ...` : F, forme (disposition) de T (`formOf`) ; une
  forme entre telle quelle dans T (paramètre, `set {T}`, réaffectation, `TclTypeEnters`) ; vers une
  forme, cast écrit ; `type cast` entre formes sans règle ; tout ou rien à la définition ; pas
  encore pour une famille. geometry.tcl (coordonnées double) déclare `polyline list.coord
  {-compact}polylinec`. `e2e.tcl` : chaîne translate, rotate, area, length, bbox, typée une fois :
  100 000 sommets, geometry.tcl 215–270 ms (liste ordinaire), 410–440 ms (polyline typée), type map
  en objets 260–300 ms, type map en cases 57–69 ms ; 1 000 sommets : 2,0–3,0 ms, 2,0–2,4, 0,8–1,1,
  0,6–0,7. t122.
* **v17m, vues** : `compactViewType` (base comptée, décalage, pas, nombre, scalaire) : tranches à
  pas des listes en cases et colonnes `P(*.x)` sans copie (14 ms → 10–25 µs pour 4 tranches de 50
  000) ; `MakeAnnotated` ne renormalise pas une vue ; `TclCompactScalarInfo`, `TclCompactElement`
  lisent les vues ; `TCL_TYPE_NOVIEW=1` pour comparer. Écriture d'une tranche en cases dans une
  liste en cases : copie des cases, sans objets. `type map -min`, `-max`. `e2e.tcl`, polylinec en
  cases : 100 000 sommets 57–69 → 27–34 ms (geometry.tcl : 245–260 ms en liste ordinaire, 345–350 en
  polyline typée) ; 1 000 sommets 0,6–0,7 → 0,28–0,35 ms. t123.
* **v17m, lappend** : `lappend L a b ...` (bytecode `lappendList`) dans une liste typée copiait la
  liste et la revérifiait entière à chaque appel : quadratique (100 000 points construits un à un :
  145 s en objets, 8,6 s en cases). Maintenant élément par élément sur place, tout ou rien
  (`TclTypedVarLappendElems`, patch `lappend-liste-typee.patch`) : 53 ms en objets, 62 ms en cases
  (liste ordinaire : 20 ms). t124.
* **v17l** (23 novembre) : écritures sur place et lectures sans copie. `b(i) = 0|1` d'un bitarray
  que seule la variable tient écrit le bit dans les chiffres du grand entier (`TclBitsSetInPlace`,
  `BitsPathWrite` à côté de `CompactPathWrite`) ; un bit se lit sans copier le grand entier
  (`TclBitsGet`, au plus 64 bits) ; `popcount` parcourt les chiffres (avant : O(n²)). `lset L i v`
  d'une liste typée d'entiers ou de flottants, tenue par la seule variable : l'élément vérifié seul
  et écrit sur place, en cases ou non (`AnnotListSetElement` ; avant : copie et revalidation de
  toute la liste à chaque lset, O(n²) pour une boucle). Corrige aussi la comparaison d'un grand
  entier annoté (`$d == 2**150` rendait 0 : `TclAnnotNumericContent` ignorait les grands entiers, et
  `INST_EQ`… ne déballait pas ; patch `comparaison-annotee-grands-entiers.patch`). Crible
  d'Ératosthène, N = 1 000 000 : liste ordinaire 246 ms, bitarray 610 ms, octets en cases 1,1 s
  (avant, N = 100 000 : 1,5 s pour le bitarray, et quadratique en cases). Reste :
  `list.bitarray(64)` écrit par `L(mot.bit)` copie encore (1 s pour 100 000). t117.
* **v17k** (20 novembre) : un seul point d'entrée pour créer une procédure, `TclCreateTypedProc`
  (`tclProc.c`), appelé par `proc`, `apply` et les quatre `TclOOMake*Method` de TclOO, à la place de
  trois copies du bloc de la v16p. Corrige deux défauts de la v17j : `oo::copy` perdait la signature
  des méthodes propres, et les types d'une méthode étaient lus dans `::oo::define` (ils le sont dans
  l'espace de la classe, comme ceux d'une procédure dans l'espace de son nom ; objet anonyme : celui
  de sa classe). Patch `procs-typees-createurs.patch`, t116 complété.
* **v17j** (20 novembre) : les méthodes TclOO acceptent les signatures typées des procédures
  (`method ajouter {{int}n} {…}`, `constructor {{string}nom; {int}stock} {…}`, `method
  {double}moitié …`, `oo::objdefine`) ; `info class definition`/`constructor`, `info object
  definition` rendent noms et défauts. Patch noyau `oo-methodes-typees.patch` (`tclOOMethod.c`,
  `tclOOInfo.c`), test t116. Reste : `variable {int}n` dans `oo::define` (accepté, ignoré ; typer
  dans le constructeur).
* **v17i** (15 novembre) : `T(chemin)`, le type d'une partie (`Emplacement(propriétés)`,
  `Liste(*.propriétés.max)`), comme `$v(chemin)` en est la valeur ; l'analogie list ↔ tableau,
  dict/produit ↔ struct. Pour VolɷDuctus : une instance est une valeur dont le type est le produit
  de ses blocs. Test t115.
* **v17h** (15 novembre) : `note get` rend les notes en ensemble, triées, jointes par « , »
  (`mm,px`, `list<int>@hello,mm`), comme `type canonic` et `{T@notes}`. Suite : VolɷDuctus selon
  CONCEPTION.
* **v17g** (15 novembre) : `list(LO:HI).T`, `list(1:Inf).T` (le « : » des chemins ; `Inf` sans borne
  ; `list(N:N)` = `list(N)`) — la cardinalité `1..n` de VolɷDuctus. Vérifiée à la construction et à
  chaque écriture. Test t114. **Le plan de la TIP (étapes 1–6) est fait** ; suite : VolɷDuctus selon
  CONCEPTION (journal des convolutions du suivi, référence typée unique, carnet typé…).
* **v17f** (15 novembre) : `{T@notes}valeur` dans un constructeur (`set v {int@this}5`,
  `{double@a,b}5`, `%XX`, le point dans la note) ; `type canonic` règle le mot reçu. Test t113 ;
  sondes 43/43.
* **v17e** (15 novembre) : les méta-types `bare`, `typed`, `noted`, `typednoted` (et leurs unions) ;
  `any` leur union, devenu l'identité (`type cast any`, `{any}a`, `list.any`, `dict.any` gardent
  type et notes, un élément nu reste nu). Une exigence vérifie l'état sans convertir ni poser de
  contrat. `type meta $v` : `{int}typed`, `{list}bare`… (représentation = nom du `Tcl_ObjType`).
  `type canonic` d'une valeur nue : `{bare}texte`. Test t112 ; sondes 42/43. Suite : `{T@notes}`
  dans les constructeurs, `{-min n}` (étape 6).
* **v17d** (15 novembre) : un seul ordre de résolution pour `set`, `type cast` et les arguments.
  Typée : même type, élargissement, variante (avant les règles) ; règles et conversions intégrées
  seulement par un cast écrit (`type cast`, `{T}$x`, à l'appel compris) — un argument typé n'est
  plus un cast (`VeutEntier $d`, d double 2.5 : refusé, au lieu de tronquer). Nue : lecteur natif,
  validation d'un nominal par sa règle depuis le sous-jacent, puis règle `any T` / `string T` (`set
  {tson}T $texte` marche). `set {Pt}p $x` : un argument = la valeur entière. Test t111 ; sondes 38
  OK sur 43 (le reste : étapes 5 et 6). Suite : méta-types (étape 5).
* **v17c** (14 novembre) : `type canonic ?-notes? V` → `{T}contenu`, `{T@n1,n2}contenu` (notes en
  ensemble trié, `%XX` hors lettres, chiffres, `_`, `.`), `{@notes}contenu` pour une valeur
  seulement notée ; contenu reconstruit selon le type ; `type parse` relit (type existant, contenu
  valide, notes posées). Aller-retour vérifié sur scalaires, conteneurs, produits nommés et
  anonymes, types d'espace, sommes, unions, nominaux, liens. Pas gardés : notes des éléments, types
  des éléments de `list.any`, `{-compact}`. Test t110 ; sondes 32 OK sur 43. Suite : ordre de
  résolution unique (étape 4).
* **v17b** (14 novembre) : l'union `{int}i | {double}d` acceptée, les formes canoniques étant
  disjointes (`16` / `16.0`) ; lecture comme `expr` (`0x10` → `i` 16, `2e1` → `d` 20.0) ;
  normalisation des éléments de `list.num` ; lecture rapide (boucles, `$P(x)` dans `expr`). `int |
  string` reste refusée. tcllib_geometry passe en coordonnées `num` : **210/210** (variantes C en
  `double`). Test t109. Détail : `noyau/LISEZMOI.md`. Suite prévue de la TIP : `type canonic` /
  `type parse`, un ordre de résolution unique, les méta-types (`bare`, `typed`, `noted`,
  `typednoted`), `{T@notes}`.
* **v17a** (14 novembre) : normalisation des nombres à la construction (`0x10` → `16`, `2e1` →
  `20.0`, `1` en double → `1.0` ; listes, dicts, produits, sommes, `lappend` sous contrat ; un
  `double` calcule désormais en double : `5 / 2` = 2.5), et notes gardées par les constructeurs de
  listes et de dicts (lues avec le type de la liste : `{double vitesse}`). Sans patch noyau. Test
  t108 ; sondes `doc/any/` 25 OK sur 36. tcllib_geometry : 199/210 (tcllib compare des textes et
  divise des entiers). Détail : `noyau/LISEZMOI.md`, discussion : `doc/PISTES-any-string.md`.
* **v16z** (7 novembre) : `apply` typé. Une lambda est une procédure sans nom : `apply
  {T}{{signature} corps ?ns?} mots…`, la liste d'arguments accepte la signature de `proc` (types,
  défauts, options, liens, variadiques), l'annotation du mot lambda est le type de retour ; les
  types sont lus dans l'espace de la lambda. Une règle de `type convert` peut typer son argument. Le
  littéral `{T}{…}` étant refait à chaque exécution, une table par interpréteur garde une Proc par
  texte (512 au plus). Patch noyau `apply-type.patch` (`tclProc.c`), test t106 ; `apply {T}$f` pose
  aussi le type de retour d'une lambda gardée dans une variable. Puis `type call ?TYPE?` : l'appel
  courant comme valeur (l'appel réifié), l'enregistrement de la signature (options sans tiret,
  variadiques en listes, liens en valeurs ; un champ sans valeur absent) ou un produit nommé
  construit depuis les locales de même nom ; `type proc` donne `record` ; test t107, utilisé par
  `exemples/attentrel` (attributs, entités TclOO, convolutions : le processus d'achat BPMN). Dans
  `attentrel`, l'effet d'une convolution sur chaque actant est, dans le type de l'actant, une
  précondition `\conduit` une postcondition (Hoare lu comme un verbe, d'après la typologie de
  l'analyse d'énoncé) : `{(Achat(état) eq "créé" \conduit Achat(état) = "demandé")}objet` ; `eq ne
  == != < <= > >= in ni && || ! + - * /`, `=` affecte après `\conduit`, `\avant X` la valeur
  d'avant, `()` l'inexistence, les unaires `\produit`, `\déduit`, `\lit` (`effets.tcl`, analyseur de
  Pratt). Chemins, valeurs et opérateurs vérifiés à la définition ; précondition vérifiée avant le
  corps, affectations appliquées et postcondition vérifiée après ; `processus` compose une chaîne
  par interprétation abstraite (ensembles pour les énumérations, intervalles pour les nombres) :
  chaque condition est nécessaire, requise (sur l'état de départ : elle devient la précondition de
  la chaîne), contingente ou impossible, une alternative ouvre des branches, et l'effet de la chaîne
  s'écrit lui-même comme un effet (`Budget(reste) >= 0 \conduit Budget(reste) >= -5000`) ; `effet`,
  `phrase`, `possibles` lisent les définitions. D'après l'analyse du procès (P(t), ses dérivées, les
  prépositions), une convolution passe par cinq phases, `pour` (préparation), `à` (inchoative :
  précondition, actants saisis), `par` (le corps), `de` (égressive : affectations, postcondition),
  `fors` (achèvement, journal) ; `phase` les observe, `quand PHASE NOM CMD` s'y accroche ; un échec
  avant `fors` défait tout (fiches des actants restaurées, produits détruits, rien au journal).
  `processus` range chaque entité selon son existence aux deux bouts de la chaîne : traversante,
  fait, consommée, flux (`() \conduit ()`, né et clos dans la chaîne) ou flux resté ouvert. Puis
  `exemples/attentrel/chantier` : un portefeuille de projets télécom chargé tel quel d'un classeur
  Excel (`xlsx.tcl`, lecture par `zipfs`), les identifiants en types lus par chemins (`CodeSite`,
  `CodeProjet` : `$c(site.dept)`, `$c(pi)`, par `type convert string …`), les jalons des « datés
  clés » en convolutions (l'ordre tiré des dates réelles, un locuteur par jalon vérifié à la phase
  `à`), et l'accueil d'un mail : l'expéditeur (carnet, nom affiché, ou question sur le rôle), le
  projet (fil, code, Pi, code-site, nom ou alias, lieu, commune), ce qui est attendu de cette
  personne, puis une proposition ou les questions qui restent. L'algèbre gagne le domaine « tout
  sauf » (`≠ ""`), celui d'un type qui refuse le texte vide. Puis `chantier/mad.tcl`, d'après le
  schéma de la page 62 du mémoire de F. Merlet (CNAM, 2024) : le processus de mise à disposition
  TOTEM au grain des verbes, les livrables (CRVT, APS, APD) en entités à automate (produit, à
  valider TOTEM, à valider client, validé, refusé), validations à deux niveaux et reprises (version
  + 1, par `\avant`), chaque losange étant deux verbes (valider, refuser) ; la livraison date le
  jalon, la validation par le client date `*_ok` ; plusieurs locuteurs par verbe (le chef de projet
  TOTEM relaie le client) ; `Abandonner`, verbe rare offert sans être proposé ; le losange «
  bailleur ? » (`Qualifier_site`, deux branches) décide de l'APS (esquisse, accord, sans note de
  calcul) ; l'algèbre resserre `a || b` quand un côté est impossible et situe une contingence dans
  sa branche ; `possible` vérifie les livrables d'un projet, `appeler` trouve les actants,
  `corbeille` donne ce que chaque rôle peut faire. Puis le rejeu d'un récit : `tableur.tcl` (xlsx,
  xlsm, ods), `hypergraphe.tcl` (une matrice d'incidence : sommets en lignes, une phrase par
  colonne, la place du mot dans la cellule ; les cadres des verbes), `rejeu.tcl` (rejouer la matrice
  sur un modèle ; un refus est une cause, avec la convolution qui manquerait, ou une cascade, ou un
  doublon ; les obligations au sens de Leibniz, est obligatoire ce que la norme rend nécessaire),
  indépendants du domaine ; `chantier/mad_rejeu.tcl` en est le lexique pour la mise à disposition
  TOTEM, sur la matrice de 74 événements de F. Merlet (`scenario_mad.ods`) : tel quel, 10 joués et
  deux causes de refus (l'EBF absente du récit, l'ordre du bureau d'études) ; complété de cinq
  hypothèses, jusqu'au go travaux. Tout ce qui suit l'exemple d'achat (le chantier, l'accueil, le
  rejeu, les lecteurs de classeurs) est sorti de `typeparse` le 09/11/2026 pour une archive séparée,
  VolɷDuctus (`volvoductus.zip`), hors fossil : `exemples/attentrel` ne garde que le moteur
  (`attentrel.tcl`, `effets.tcl`) et l'achat. Feuille de route décidée : 1. les tables comme jeux
  d'essai pour construire ontologie, processus, normes (en cours) ; 2. le flux des mails dans la
  corbeille, classés aussitôt, avec les questions ; 3. les vues à la demande (tableaux Excel,
  tableau de bord, journaux en phrases, planning, répertoire, pièces et documents liés). Constat sur
  TIP 764 : une valeur non typée passée à un paramètre `{Jour}d` n'entre pas par la règle `type
  convert string Jour` (le cast intégré par la base l'accepte sans la valider) ; une valeur typée
  `{string}` y passe. Prochaines étapes envisagées : `induit` (file d'événements, cause au journal),
  le temps et les promesses, les relations, puis un type `obj` par prototype (propriétés typées lues
  par chemins, méthodes à signature, type constaté après coup par `type portrait`, copie =
  reproduction). Puis le prototype `exemples/ffi` : `ffi::fn LIB {R}nom {signature}` appelle une
  fonction de bibliothèque partagée depuis sa signature typée (types binaires pour les données,
  `{var.T}` pour un paramètre de sortie, `ffi::callback` et une lambda typée pour un rappel), par un
  talon C compilé avec le compilateur et le cache de cproc, sans libffi ; `libc.tcl` : `hypot`,
  `strlen`, `getenv`, `timespec_get`, `modf`, `qsort`. Reste : TclOO, les commandes à deux formes
  d'appel ; pour ffi, les structs par valeur, l'encodage des structs dans le talon, `errno`.
* **v16y** (6 novembre) : `type debug`, la mise au point par les notes. Une note `@nom` est une note
  d'instrument (jamais un type) : `{@trace}` signale chaque commande qui reçoit la valeur
  (procédures, listes, `foreach`, paramètres nommés, `fichier:ligne`), `{@step}` s'y arrête avec une
  invite (`c s r o q w v p`, commande Tcl sur place) ; `s` et `type debug next` font le pas à pas ;
  `type debug hook` pour un journal ou une assertion ; `type debug when NOM EXPR` pour une note
  conditionnelle ; `type debug console`, une fenêtre Tk (pile, variables avec type et notes,
  journal, commande dans le cadre choisi). Le crochet par défaut est dans `tclTypeDebug.tcl`, mis en
  chaîne C dans `tclTypeDebug.h` par `gen_typedebug.tcl`. Puis les 61 échecs de `make test` triés et
  résolus (4 patchs noyau) : plus d'annotation devant `] } ) = < > ! & | ^ ? , ; ~ %` (l'accolade
  mal placée redevient une erreur), le résultat d'une fonction de `expr` à nouveau converti
  (`abs(0x10)` rend 16), l'arbre de `Tcl_ParseExpr` corrigé pour les parenthèses et les tuples de
  TIP 759, tests mis à jour. Il ne reste que les 8 échecs `httpProxy` d'un Tcl 9.0 d'origine.
  Exemple `exemples/bulletin` (les quatre étapes). Signatures : une option peut être un lien
  (`{var.T}-o`), le défaut calculé d'une option voit les arguments ; exemple `exemples/signatures`
  (une `lsearch` en huit lignes de signature, l'exemple de TIP 460, comparaison avec les TIP 288,
  457, 460, 479, 480), test t104. Puis les variadiques n'importe où : `{T}args...` (sans défaut au
  moins un, avec `?=` zéro ou plus, les champs d'après depuis la fin, un produit s'étale sur ses
  champs : `foreach`, `dict set`, `dict create` s'écrivent en signature), test t105. Restent :
  `apply` et TclOO, les commandes à deux formes d'appel. Les notes ordinaires deviennent des
  proto-types : `type debug notes`/`report` les inventorient (lieu, commandes, valeurs), proposent
  le type voisin d'une faute de frappe, et vérifient après coup les valeurs vues quand le type est
  défini. Test t103. Pas de patch noyau.
* **v16x** (6 novembre) : `return {v:}$x` sous `eval`, `uplevel`, `switch -matchvar` : le retour
  étiqueté est rendu dans le type de la procédure typée avant que l'étiquette expire
  (`TclAnnotExpireFromRet`, patch `retour-etiquette.patch`, test t102). Aussi : cproc sous Windows
  avec tcc 0.9.27 (`_Static_assert` de secours dans `type {c!}export` et dans le C de cproc,
  contrôle 32/64 bits).
* **v16w** (6 novembre) : sommes et unions. Une somme (`,`) écrit sa variante dans sa valeur (`i 5`,
  `fahrenheit 50.0`, le littéral seul) : rien n'est deviné, la variante passe par la chaîne,
  l'égalité la voit ; toute variante typée a un nom. Une union (`|`) est la charge seule, ses
  alternatives doivent être disjointes (refus à la définition). `{-strict}`, `{-deduce}` et
  l'avertissement disparaissent ; `type variant`, `type is {union?}` ; `opt(T)` = `some X` / `none`
  ; toute valeur se lit en `string` ; `$f(w)` lit la charge courante ; produit à un champ
  `{{double}r}cercle`. Diagnostic et décision : `doc/DIAGNOSTIC-SOMMES.md`. Unions dans la géométrie
  et tcllib (210/210). Reste : `return {v:}` hors compilation.
* **v16v** (6 novembre) : chemins compilés gardés (dans l'objet index, ou une table par thread),
  cache (type, indice) pour `$p(x)`, pas d'enveloppe aux étapes intermédiaires ; `lindex`/`lassign`
  lus directement dans le contenu d'une valeur typée (`TclAnnotFastIndex`), rangement direct d'une
  valeur typée réglée dans une variable sans contrat ; fonctions mathématiques sur `$p(x)` en
  `loadFieldNum`. `$s(a.x)` 869 → 111 ns, `lassign $p x y` 389 → 66 ns ; étape 2 du tutoriel 1,2–1,6
  fois l'étape 1. Patchs `expr-fonctions-champs.patch`, `execute-lecture-typee.patch` ; test t101 ;
  `exemples/tutoriel/chemins.tcl`. Sans changement de sens.
* **cproc en trois étapes** (6 novembre) : `exemples/cproc/cproc1_tcl.tcl` (Tcl), `cproc2_type.tcl`
  (générateur typé : sommes `kind`, `defval`, produits `field`, `cblock`, `cdef`, `cconfig` sous
  contrat ; même C produit), `cproc.tcl` (liaison des appels en C : positionnels, défauts constants,
  valeurs nues ou du bon type, résultat typé par (V, T) ; repli sur la procédure typée cachée
  `_cprocN_nom` avec les mêmes mots, donc les mêmes messages). `distance` 0,98 → 0,28 µs. Trois
  points du modèle relevés : une somme ne se caste pas en `string` (`{}$v`) ; `return {v:}[list …]`
  perd une somme stricte imbriquée ; `switch -regexp -matchvar` fait expirer l'étiquette de `return
  {v:}…`.
* **Tutoriel** (6 novembre) : `doc/TUTORIEL.fr.md` et `exemples/tutoriel` — des polygones en trois
  étapes (Tcl, Tcl typé, Tcl + C par `cproc`), mêmes appels et mêmes résultats (`essais.tcl 1|2|3`),
  mesures (`vitesse.tcl`). `cproc` corrigé : nom relatif (`cproc poly::aire` depuis l'espace
  global), fonction C du nom d'une struct (renommée `cproc_boite`), plus de boucle infinie après un
  échec de compilation.
* **Exemple `zip`** (6 novembre, sur v16u) : `exemples/zip/zipmem.tcl` — le format zip en types
  binaires (`::zipmem::eocd`, `entry`, `local`, zip64), `zipmem::open/names/read/text`,
  `zipmem::source`, `zipmem::install` (puis `source app.zip` exécute `main.tcl`, les `source`
  relatifs lisent l'archive en mémoire) ; tcllib en zip (5 455 membres) : ouverture 14 ms, membre
  0,16 ms (zipfs : 26 ms, 0,21 ms). Correction de `filebinary.tcl` : `at(N).list(...)` en tête.
* **Exemple `cproc`** (5 novembre, sur v16u) : `exemples/cproc` — `cproc {T}nom {signature typée}
  {corps C}` ; la signature est liée par Tcl, la colle Tcl↔C (structs par `type {c!}export`, spans
  pour les listes, en place sur les cases) est générée, compilée par gcc ou tcc dans une
  bibliothèque en cache, stubs initialisés sans `libtclstub`. `tcllib_geometry/geometry_cproc.tcl` :
  210 tests de tcllib passent (gcc et tcc). Limites : pas de sommes/dicts en argument ; liaison en
  Tcl (≈0,6 µs par appel).
* **v16u livrée** (5 novembre) : espaces de noms des types — `type def` range le type dans l'espace
  courant (`::geom::point`), un nom se résout comme une commande (courant, `namespace path`,
  global), la signature d'une procédure dans l'espace de la procédure, le corps d'une famille dans
  le sien ; `type get` donne le nom qualifié (simple pour un type global) ; `namespace delete`
  retire les noms. Une valeur typée garde en vie la table de types de son interpréteur (plus de
  lecture après libération après `interp delete`). `type {c!}export` : struct nommée par le dernier
  mot.
* **v16t** (5 novembre) : une chaîne est un scalaire, un produit un conteneur — un produit typé se
  déplie en ses champs dans la vue liste (`llength $P` = 2, `lassign $P x y`, `concat`), un scalaire
  typé reste UN élément, les éléments d'une `list.string` restent typés dans les parcours (la v16s
  les rendait nus : `{hello world}` redécoupé dans une boucle imbriquée) ;
  `doc/CARTOGRAPHIE-EIAS.md` (tensions avec EIAS, sondes dans `doc/cartographie/`) ; géométrie sans
  `{*}`, `geom.c` sans `Tcl_AnnotatedGetParts`.
* **v16s** (5 novembre) : optimisations — champs des signatures typées en locales compilées, types
  résolus une fois, pas de liste `args`, produits de scalaires vérifiés champ par champ ; éléments
  des listes de scalaires nus dans les boucles, `lassign`, `lrange` (`lindex` reste typé) ; `lrange`
  ne traite plus que la tranche ; écritures sous contrat sans copie. Patch
  `procs-typees-locales.patch`. math::geometry typé à parité avec tcllib sur les polygones.
* **v16r** (5 novembre) : dépliage — `proc {{*}T}nom` vérifie le résultat comme un `T` et le rend en
  liste ordinaire, `{{**}T}` en dict (profond ; `type {{*}T}mot` de même) ; appliqué aux procédures
  de `exemples/tcllib_geometry` qui rendent des points.
* **v16q** (5 novembre) : options et drapeaux des procédures typées — un champ `-x` est une option
  (`{flag}-decreasing`, `{int}-index ?= -1`), préfixes uniques, `--` ; une somme donne des options
  exclusives (`{"ascii", "dictionary", {string}command}-mode ?= ascii`), une variante produit des
  options dépendantes ; `{T}-o` un groupe réutilisable. Pas de patch noyau. (Exemples
  `bench_procs.tcl`, `bench_options.tcl`, et `tcllib_geometry` : math::geometry de tcllib reformulé,
  les 210 tests de tcllib passent ; son cœur en C, `geom.c`, avec les structs de `type {c!}export`.)
* **v16p** (5 novembre) : procédures typées — liste d'arguments en type produit (`proc {pt}decale
  {{pt}p; {double}dx ?= 0} {…}`), positionnels puis étiquettes, `{list.T}args`, `{var.T}n` (upvar
  automatique), type de retour par l'annotation du nom (cast au retour normal, `return {v:}$x`
  choisit la variante d'une somme, `return {T}$x` n'est qu'une note locale), `type proc`, `info
  args`/`info default` ; patch `procs-typees.patch`.
* **v16o** (4 novembre) : une variante dont le type est un produit se construit par ses champs
  (étiquettes, positionnel, chemin à travers la somme `set {S}x(v.(f,g)) …`, calculable) ; `type def
  NOM` rend la définition (de `S`, `S.v`, `P.f`) ; texte enrichi sans table ni `eval` (voir
  `noyau/LISEZMOI.md`). (v16n : `type is {disjoint?}S`, `type def {-strict}S` / `{-deduce}S`,
  avertissement pour une somme qui se recouvre sans option, options multiples `{-a,-b}`.) (v16m, 3
  novembre : piste B, une annotation expire avec la commande qui reçoit le mot ; plus de cast
  immédiat (ni `{T}$x`, ni `{list}`/`{dict}`) ; `foreach`, `lmap`, `dict for`, `dict map`, `lassign`
  résolvent leurs listes (instruction `annotSettle`) ; `type {T}mot`, le cast explicite ; patch
  `piste-b-expiration.patch`, et `doc/PISTES-annotations-locales.md` pour la discussion.) (v16l, 2
  novembre : cast immédiat de `{T}$x` (variable seule), étiquettes `{nom:}` pour les champs et les
  variantes, patch `cast-immediat-etiquettes.patch`.) (v16k : `TCL_TOKEN_ANNOT` passe de 512 à 2048
  (512 est `TCL_TOKEN_CMD_IN_EXPR` dans la série TIP 759 pour 9.1), patch `jeton-annot-2048.patch`.)
  (v16j : `type forget T ?T ...?`, oublier la définition d'un type (voir `noyau/LISEZMOI.md`).)
  (v16i, 26 octobre : exemple `exemples/matrices` (matrices en cases lues et fabriquées en C, lot lu
  comme un tableau `matrix3[n]`) ; `$M(i.j)` lu directement depuis une vue (matrice d'un lot) et
  dans une liste typée ordinaire (déterminant 16,7 -> 1,8 µs).) (v16h : listes de taille fixe en
  cases — `type def {-compact}m list(3).list(3).double`, et à N dimensions ; `$M(i.j)` lu et écrit
  directement dans la case (0,9 -> 0,2 µs ; 2,2 -> 0,14 µs) ; correction de `lset L i j v` sur une
  liste en cases (mémoire libérée).) (v16g : `set {T}x a b…` d'un produit de scalaires deux fois
  plus rapide (1,3 -> 0,6 µs : voie rapide sans copie, `x` variable locale compilée, patch
  `set-type-local-compile.patch`) ; `$a(x)` lu comme nombre aussi pour `& | ^ << >> ~` (patch
  `expr-champs-bits.patch`).) (v16f : `$P(*)` rapide (2,4 -> 0,7 µs) ; `cstruct.c` : voie objet par
  `tclAnnotatedApi.h`, lecture en place en forme compacte (2,5 ms -> 24 µs) ; banc cstruct mis à
  jour.) (v16e : affectation par tuple `(a, (b, c)) = v` compilée en une instruction (`tupleAssign`,
  patch `expr-tuple.patch`) ; `maj.sh` : patchs déjà appliqués reconnus même quand un patch suivant
  a retouché leur contexte, variable `TMP` renommée (MSYS2).) (v16d : codec C pour les tailles
  calculées et les préfixes, `at(EXPR).T` et les liens `*(ORIGINE,REPR).T` (opt(T), listes chaînées)
  ; `TclType` gagne `binAtBody`.) (v16c : `X is T = v` compilé (instruction `declareLocal`), `$a(x)`
  lu comme nombre dans `expr` (instruction `loadFieldNum`, directement dans la case en forme
  compacte), `nom = v` par `storeScalar` ; patch `expr-declaration-champs.patch`.) (v16b : numéro de
  version lisible (`typeparse/VERSION`, `tcl::unsupported::typesversion`, affiché et vérifié par
  `maj.sh` ; `version.tcl` devine celle d'un tclsh plus ancien). (v16a : codec C pour les chaînes,
  les sommes de littéraux et les sommes balisées.) (v15z : `lappend` sous contrat en temps
  linéaire.) (v15y : Tcl annoté, patch `donnees-interp.patch`, la structure `Interp` change.) Le
  détail de chaque version est
  dans `noyau/LISEZMOI.md`, une section par version, de la v14 à la v16i en fin de fichier.
* **Vérifié pour la v16i** (côté Claude, Linux) :
  - les 68 tests de `tests_tclsh` qui ont une sortie attendue passent (Linux ; MinGW64 chez
    l'utilisateur pour la v16b) ; les autres tournent sans erreur ;
  - sorties de tous les tests et exemples identiques avec et sans forme compacte
    (`TCL_TYPES_COMPACT=0/1`) ;
  - valgrind propre dans les deux modes sur tous les tests et exemples, sauf les fuites
    bénignes à la sortie de `exemples/executable_pe.tcl` (appel à `exit`) ;
  - suite complète de Tcl (`make test`) : depuis la v16y, 8 échecs, exactement ceux d'un Tcl 9.0
    d'origine ici (`httpProxy`, sans réseau) ; 51 095 tests, 45 114 passés, 5 973 sautés.
* **Planning** : document en ligne « TIP 764 — planning de travail »
  (https://claude.ai/artifact/2npXGRaYukdjpbXcwH3pne), liste à cocher des points. C'est la
  référence pour la suite.
* **Documentation** :
  - `doc/ANNOTATIONS.{fr,en,de,nl,es,pt,it}.md`. Le français est la référence ; son § 17 tient la
    liste des points ouverts, son § 15 les mesures de performances ;
  - `MANUEL.md` et ses traductions `MANUAL.*.md`, plus anciens ;
  - notes de patch dans `noyau/LISEZMOI.md`, ordre d'application dans `noyau/ORDRE.txt`.

### Versions depuis la v13

| version | contenu |
|---|---|
| v14 | contrat par le nom : plus d'adoption, bit `VAR_CONTRACT` posé seulement par une déclaration |
| v15 | collections et éléments : seules `list` et `dict` se déplient ; chemin `*` |
| v15b–v15f | cast produit → collection ; conversions EIAS ; somme choisie par un champ ; `incr`/`append`/`lappend`/`dict set` par chemin ; nominal de collection |
| v15g | performances de l'étape annotée (aire 50,9 → 14,1 ms) |
| v15h–v15l | construction par chemin ; `set` à un argument ; `;` et `,` mêlés ; variante inactive ; étiquette d'un autre produit |
| v15m | variantes de même forme : erreur `TCL TYPE AMBIGUOUS`, la variante courante départage |
| v15n | règles de conversion entre variantes d'une somme |
| v15o | fuite de `lset` via `TclLsetList`, type perdu par `lpop` |
| v15p | forme compacte (prototype), `tcl::unsupported::abi` |
| v15q | `type def {-compact}T`, `type is {compact?}T`, `type {c!}export T` |
| v15r | `exemples/geometrie/geo.c` écrit avec les fonctions de stub prévues (en-tête `tclAnnotatedApi.h`) |
| v15s | procédures typées : cache du classement, déclaration directe, variables locales compilées |
| v15t | `type def {-compact}P` sur un produit ; listes champs d'un produit en cases ; `bench.tcl` rapporté au Tcl nu |
| v15u | `foreach`/`lmap` parcourent le contenu d'une liste typée (patch `boucles-typees.patch`) ; `bench.tcl` en markdown |
| v15v | cache du champ pour `$a(x)` ; nombres typés lus directement par `expr` (patch `expr-nombres-types.patch`) |
| v15w | `type binary encode`/`decode` par copie des cases quand la disposition est celle des octets |
| v15x | cast vers une liste en cases sans objet par élément ; `Tcl_AnnotatedCreateCells` (Bézier en C x 77) |
| v15y | boucles en cases, champs typés sur place, `X is T = v` direct, pointeurs de données dans `Interp`, mémo des types |
| v15z | `lappend` sous contrat sur place (7,7 s → 15 ms pour 20 000 points) |
| v16a | codec C : chaînes fixes et `z`, littéraux, sommes balisées ; `type binary decode` ne convertit plus les données inutilement |
| v16b | `typeparse/VERSION`, `tcl::unsupported::typesversion`, versions affichées et vérifiées par `maj.sh`, `version.tcl` |
| v16c | instructions `declareLocal` (`X is T = v`) et `loadFieldNum` (`$a(x)` nombre dans `expr`), `nom = v` par `storeScalar` (patch `expr-declaration-champs.patch`) |
| v16d | codec C : tailles calculées et préfixes, `at(EXPR).T`, liens `*(…)` (opt, listes chaînées) |
| v16e | affectation par tuple : instruction `tupleAssign` (patch `expr-tuple.patch`) ; `maj.sh` plus sûr |
| v16f | `$P(*)` rapide ; `cstruct.c` par `tclAnnotatedApi.h` (cases lues en place) ; banc cstruct mis à jour |
| v16g | `set {T}x a b…` rapide (produit de scalaires, variable locale compilée) ; `loadFieldNum` pour les opérateurs de bits (patchs `expr-champs-bits.patch`, `set-type-local-compile.patch`) |
| v16h | listes de taille fixe en cases (matrices, N dimensions) ; `$M(i.j)` lu et écrit dans la case ; `lset` profond sur une liste en cases corrigé |
| v16i | exemple `exemples/matrices` (C) ; lecture directe de `$M(i.j)` depuis une vue et dans une liste ordinaire |
| v16j | `type forget T ?T ...?` : le nom redevient libre ; valeurs et variables déjà typées gardent l'ancienne définition |
| v16k | `TCL_TOKEN_ANNOT` = 2048 (patch `jeton-annot-2048.patch`), pour laisser 512 à `TCL_TOKEN_CMD_IN_EXPR` de la TIP 759 |
| v16l | `{T}$x` : cast immédiat ; étiquettes `{nom:}` pour champs et variantes, plus de « contexte d'abord » |
| v16m | piste B : expiration des annotations à la fin de la commande qui reçoit le mot (instructions `annotMark`, `annotExpire`) ; plus de cast immédiat ; boucles et `lassign` résolvent leurs listes (`annotSettle`) ; `type {T}mot` |
| v16n | sommes : `{disjoint?}`, `{-strict}`, `{-deduce}`, avertissement ; options multiples `{-a,-b}` |
| v16o | variantes construites par leurs champs (étiquettes, chemin à travers une somme) ; `type def NOM` rend la définition |
| v16p | procédures typées : arguments en produit, étiquettes, `{list.T}args`, `{var.T}` (upvar), type de retour, `type proc` (patch `procs-typees.patch`) |
| v16q | options et drapeaux : champs `-x`, `{flag}`, préfixes, options exclusives (somme), dépendantes (variante produit), groupe `{T}-o` |
| v16r | dépliage du résultat : `{*}T` (liste), `{**}T` (dict), en retour de procédure et dans `type {…}mot` |
| v16s | optimisations : liaison des arguments, listes de scalaires nues dans les parcours, `lrange` en tranche, écritures sous contrat (patch `procs-typees-locales.patch`) |
| v16t | produits ouverts dans la vue liste, chaînes atomiques (fin de la règle B) ; cartographie EIAS |
| v16u | espaces de noms des types ; descripteurs comptés (une valeur survit à son interpréteur) |
| v16v | chemins compilés gardés, lecture typée rapide (`lindex`, `lassign`, rangement) ; patchs `expr-fonctions-champs.patch`, `execute-lecture-typee.patch` |
| v16w | sommes balisées (`variante charge`), unions `\|` disjointes ; plus de `{-strict}`/`{-deduce}` ; `type variant` |
| v16x | étiquette d'un retour lue hors compilation (patch `retour-etiquette.patch`) ; `_Static_assert` de secours (tcc 0.9.27) |

## 2. Installation et tests (chez l'utilisateur, MinGW64)

    bash typeparse/maj.sh [typeparse.zip]     # extrait, copie les sources de types, applique
                                               # les patchs NOYAU de ORDRE.txt (-F0), make clean,
                                               # recompile, puis compare tests_tclsh/*.tcl à leur
                                               .out
    bash typeparse/maj.sh --help               # options : -n, -y, --no-build, --no-test, --commit
    "msg"
    app/bin/tclsh90.exe typeparse/version.tcl  # version du tclsh installé (devinée avant la v16b)

À chaque livraison : changer `TCL_TYPES_VERSION` (`tclTypes.h`) ET `typeparse/VERSION` ensemble.

Les sources de types (`tclTypes*.{c,h}`, `tclTypesOps.h`, `tclAnnotObj.c`, `tclTypedVar.c`,
`tclTypePath.c`,
`tclTypeGeneric.c`, `tclTypeParse.c`, `tclVarRef.c`) sont livrées ENTIÈRES à la racine de
`typeparse/` et copiées dans `generic/` ; elles ne sont jamais patchées. Seules les sections
« noyau » des patchs s'appliquent (tcl.h, tclInt.h, tclParse.c, tclCompile.c/.h, tclCompCmds.c,
tclCompExpr.c, tclExecute.c, tclVar.c, tclStringObj.c, tclBinary.c, tclTest.c, …).
`tclCompact.h` et `tclAnnotatedApi.h` sont pour les extensions (non copiés dans `generic/`).

Quand une structure de `tclTypes.h` / `tclTypesInt.h` change (v15p, v15s), tout doit être
recompilé : `maj.sh` fait `make clean`. Des objets périmés donnent une corruption du tas.

## 3. Reconstruire l'environnement de travail (côté Claude)

* **Base** : `https://github.com/tcltk/tcl.git`, branche `tip-759b_tcl90` (TIP 759 de
  l'utilisateur), commit `f9e939e312bf12c501d09dd3abbc1c01b0812a5d`. Puis les sources de types du
  zip copiées dans `generic/`, et les patchs de `noyau/ORDRE.txt` dans l'ordre (sections noyau).
* **Arbres gardés** (un clone par usage, sous `tclsrc/`) :
  - `atom` : version de travail ; `cd unix && ./configure && make -j8` ;
  - `atom_ref` : version de référence (v15) pour comparer sorties et suite Tcl. À défaut,
    la livraison précédente ;
  - `pur`, `pur_ref` : mêmes sources, `./configure --disable-shared 'CFLAGS=-O0 -g -DPURIFY'`,
    pour valgrind (sans PURIFY, l'allocateur de Tcl masque les erreurs).
* **Vérifications pour chaque point** :
  1. reproduire, expliquer la cause dans les sources, corriger ;
  2. tests de `tests_tclsh` comparés à leur sortie attendue, `tNN_x.out` **ou** `tNN_x.tcl.out`
     (t24 à t40, t57), avec `LANG=C.UTF-8`, comme le fait `maj.sh` ; une sortie attendue ne
     doit pas dépendre du système (pas de `/proc`, de chemins, de tailles de pointeur) ;
  3. sorties de tous les tests et `exemples/*.tcl` comparées à celles de `atom_ref` (seuls
     les écarts voulus) ;
  4. mêmes sorties avec `TCL_TYPES_COMPACT=0` et `=1` ;
  5. valgrind (`-q --leak-check=full`, arbre `pur`) sur tous les tests et exemples dans les deux
     modes ; compter `Invalid|definitely|uninitialised` ;
  6. `make test` complet : seuls les 8 échecs `httpProxy` (réseau) doivent rester ;
  7. nouveau test `tNN_*.tcl` + `.out` ; patch noyau éventuel (diff contre une copie
     `.avant_…` du fichier) ajouté en fin de `ORDRE.txt` ;
  8. section dans `noyau/LISEZMOI.md`, mise à jour de `doc/ANNOTATIONS.fr.md` si le comportement
     visible change, point coché ou complété dans le planning ;
  9. archive : `zip -qr typeparse.zip typeparse -x '*.so' '*.o'`.
* Le banc C sur maquette (`typeparse/test/`) ne compile plus depuis longtemps ; ce n'est pas une
  régression.

## 4. Décisions de conception arrêtées

**Valeurs annotées**
* Valeur annotée A = (V contenu, T référence de type). Une annotation locale (`{-x}`, `{x?}`,
  `{x!}`) ne vit qu'entre l'appelant et la commande ; posée sur une valeur, elle ne garde que le
  contenu.
* Résolution d'une annotation : dans le contexte d'abord (variantes d'une somme, champs d'un
  produit), puis les types globaux ; sinon c'est une note. Une annotation ne vient jamais du
  contenu d'une chaîne.
* **Contrat par le nom (v14)** : seule une déclaration (`set {T}v`, `x is T = v`, `lappend {T}M`…)
  pose un contrat ; une variable non déclarée reçoit une valeur typée sans contrat. Sans contrat,
  une modification est un calcul ordinaire ; sous contrat, le résultat est vérifié au rangement
  et un refus laisse la variable intacte.
* **Scalaires et conteneurs (v16t)** : `list`, `dict` et les produits se déplient dans la vue
  liste (un produit en ses champs, chacun typé) ; un scalaire typé (chaîne, nombre, littéral), un
  lien est UN élément ; une somme prend la nature de sa variante active. (v15 à v16s : « règle
  B », un produit était UN élément.)

**Sommes**
* Déduction de la variante : la plus stricte. Plusieurs variantes également strictes = erreur
  `TCL TYPE AMBIGUOUS T v`, le message propose `{variante}valeur` et `set {S}v(variante) valeur`.
  **Décision implicite gardée** : à égalité, la variante courante de la variable départage.
* Conversions entre variantes d'une même somme (v15n), faites sur une copie.

**Construction d'un produit (v13)**
* 1 argument de même type = copie ; `{T.champ}valeur` ; *n* valeurs pour *n* champs =
  positionnel ; 0 argument = défauts ; sinon `wrong # args … write {field}value or set
  {T}var(field,...)`.
* Étiquettes : tout ou rien ; une étiquette portée par une variable compte.

**Chemins** (`tclTypePath.c`)
* Opérateurs `,` `.` `:` `( )`, `*` unaire et `*` seul (toutes les parties) ; construction
  `set {rect}R((A,B).(x,y)) …`.
* Le chemin ne substitue rien : dans `{…}` et `${…}`, `$` et `[` sont des erreurs. Les valeurs
  substituées par Tcl dans `$nom(...)` sont atomiques (`pathindex`, `INST_INDEX_CONCAT`).
* Côté noyau : `TCL_TOKEN_INDEX` par `Tcl_ParseVarIndex`, repli exact sur la règle Tcl 9 quand
  l'index n'est pas bien formé (`info complete` inchangé).

**Forme compacte (v15p, v15q)**
* Seulement les formes canoniques ; `int(s,n)`, `int(u,n)`, `double` ; alignement naturel
  (mesuré par `tcl::unsupported::abi`) ; commandes sous `tcl::unsupported::compact`.
* `type def {-compact}T` : l'annotation est sur le nom du type ; la valeur est normalisée à la
  construction ; les conversions se font sur une copie. Interrogation `type is {compact?}T`
  (ou `$v`). Export : `type {c!}export T` (en-tête C avec `_Static_assert`), `{llvm!}` prévu.
* API C pour les extensions : `tclAnnotatedApi.h`, fonctions `static inline` en attendant des
  entrées de stub (`Tcl_AnnotatedGetType`, `Tcl_AnnotatedCreate`, `Tcl_AnnotatedGetParts`,
  `Tcl_AnnotatedGetCells`). Exemple : `exemples/geometrie/geo.c`.

**Binaire**
* `type binary` / `chan binary` ; liens `*(origine,repr).T`, `-linkdepth`, référentiels nommés,
  `-dedupe` ; codecs C pour les cas mesurés, repli sur le codec Tcl (`set ::tcl_typebinaryc 0`).

## 5. Prochaine étape

**Performances.** Après la v16c, l'étape annotée de l'exemple `geometrie` est à 1,1 à 2,8 fois
le Tcl nu, les voies C de 3 à 150 fois plus rapides que lui. `X is T = v` est une instruction
(`declareLocal`), `$a(x)` opérande d'un opérateur arithmétique est lu comme nombre (`loadFieldNum`,
≈ 60 ns). Le codec C couvre depuis la v16d les tailles calculées, les préfixes, `at(...)` et les
liens (restent : référentiels nommés, `-linkdepth` fini, `-dedupe`, lien nul à défaut). Restent
aussi : de vraies entrées de stub (les fonctions de `tclAnnotatedApi.h`), les appels de
procédure (avec les signatures), la vue fabriquée par chaque `lindex` d'une liste en cases.
`set {T}x a b…` est passé en v16g de 1,3 à 0,6 µs pour un point (`X is point = (…)` : 0,2 µs) ; le
reste
est l'appel de `::tcl::annotraw` (objet annoté créé puis libéré à chaque tour, texte du type relu) :
le compiler sans cet appel serait l'étape suivante.
Bancs : `exemples/geometrie/bench.tcl` et `bench_parties.tcl` ; profil avec callgrind.

Les autres points ouverts sont dans le planning et au § 17 de `doc/ANNOTATIONS.fr.md`, entre
autres :
* valeur « inexistante » en général (`opt(T)` ne couvre que les liens binaires) ;
* annotation de commentaire `{#}`, du premier mot, de déclaration dans `proc` ;
* notes par élément d'une liste typée ;
* forme compacte : cases à pointeurs (listes de taille variable, chaînes), `lindex` sans vue neuve,
  `lappend` en temps
  constant, `{-compact}` pour une famille ;
* `type {c!}export` pour les types récursifs, cible `{llvm!}`, sens inverse (en-tête C →
  `type def`) ;
* codecs C pour sommes, liens et tailles calculées ;
* exemples `arbre_var.tcl` et `defauts_calcules.tcl` à corriger ; banc C sur maquette.

**Optimisations à prévoir : AoSoA et tranches à pas (notées le 10 décembre 2026).**
Banc (100 000 points en blocs de 8 : `type def {-compact}bloc {{list(8).double}x;
{list(8).double}y; {list(8).double}z}`, `list.bloc`) : 34,5 octets par point contre 137,5 en
Tcl ordinaire, mais l'accès 3 à 18 fois plus lent (somme 36–39 ms contre 13–25 ; accès
direct 44 contre 11–14 ; `$N(*.x.*)` 60–81 contre 3–5 ; en AoS, `$P(*.x)` est une vue en 33 µs).
* *Feuille à pas constant → vue à pas* : quand `pathprofile` dit `cells stride S offset O`
  pour une seule feuille (`$N(*.x.2)` : pas 192, décalage 16 ; `$P(0:end:2.x)` en AoS : pas
  96), le lecteur fabrique la vue au lieu de rassembler élément par élément (aujourd'hui
  seul `*.champ` en un pas a sa vue). Le profil donne déjà les nombres.
* *Pas à deux niveaux* (`cells stride 192 offset 0, 8 leaves` : `$N(*.x)`, `$N(*.x.*)`) :
  une vue à deux dimensions (longueur de rangée, pas entre rangées), ou au moins une copie
  en un passage dans un tableau de doubles neuf.
* *Le bloc et sa colonne en vue* : dans `foreach b $N {…}`, `b` n'est pas une vue des
  cases du bloc (`storage` : `list`), ni `$b(x)` (`list`, type `list(8)<double>`), alors que
  `$N(1.x)` en est une (`cells element`). Mesuré (12 500 blocs) : la boucle seule 0,3 ms,
  avec les trois lectures `$b(x) $b(y) $b(z)` 48 ms (~1,3 µs par lecture ; `lassign` en
  Tcl ordinaire : 1,8 ms en tout). Que l'élément d'une liste en cases rendu par `foreach`
  soit une vue du bloc, et `$b(x)` une vue de ses 8 cases.
* *La boucle lit la vue* : avec les deux, `foreach x $N(*.x.*) y $N(*.y.*) …` devient une
  passe vectorisée sur des doubles (`VecColumnNums`), sans objets.
* *Chemin à rangs calculés* : `$N([($i/8)].x.[($i%8)])` repasse par l'analyseur à chaque
  appel (le cache ne garde que les rangs écrits en chiffres) : garder la forme `N.x.M`,
  les rangs revus à chaque lecture.
* *Seuil de vectorisation sur la longueur réelle* : une boucle intérieure de 8 éléments
  (`foreach x $b(x) …`, 1 250 appels) est vectorisée et coûte plus que la boucle ordinaire
  (notre build 23–25 ms contre 13–21 en Tcl 9.0.5 nu, même écriture ordinaire).
* *Écriture sur les tranches* : une tranche en DERNIER pas s'écrit (`set P(0:end:2) …`,
  `set F(1:end:3) …`, `set N(1.x.0:end:2) …`, `set P(2.(x,y)) …` : longueur et type
  vérifiés, cases gardées) ; une tranche ou `*` suivie d'autres pas est refusée
  (`set P(*.x) …`, `set P(0:end:2.x) …`, `set N(*.x.2) …` : « only simple names can be
  assigned, not ranges or tags »). À ouvrir avec les vues à pas : écrire une colonne à pas
  directement dans les cases.

**Optimisations futures de la vectorisation (notées le 3 décembre 2026).**
* *Colonnes en cases copiées deux fois* (voie complexe, `VecScriptRun`) : la colonne est lue
  en `MNum` (16 octets, entier ou double) avant de savoir quel programme servira, puis recopiée
  en doubles contigus pour les programmes flottant et par blocs. Pour des cases, la disposition
  dit d'avance que la partie est un `double` : décider avant de lire, rassembler directement
  en doubles (une copie pour un produit, à pas), ne faire les `MNum` que si le programme
  linéaire sert ; aucune copie pour une liste de doubles simples (pas de 8, les blocs lisent
  les cases elles-mêmes : corps pur, liste tenue) ; `double(32)` : une conversion. Environ 40
  des 92 instructions par élément de `s + $a(x)*$a(y)` ; gain attendu : une soixantaine.
* *Seuil des corps sans chemin* (`VEC_MIN` 16) : à remesurer depuis la voie complexe
  linéaire.
* *Résidu interprété* (~25 instructions par opération) quand il n'est pas un cumul `s op T`.
* *Essai de `vecfor`* : ~2 000 instructions pour une boucle trop courte à borne en variable
  (appel de commande) ; une instruction dédiée, ou un garde en bytecode sans erreur possible.
* *Plan de la vectorisation* (ordre convenu) : (2) `for` compté ramené à un `lseq` (fait),
  (3) boucles imbriquées (i, j) et produit de matrices général (fait pour lmap/foreach ; reste
  lappend, for imbriqués), (4) `$P(*.x)` lu dans les
  cases, (5) `lmap`/`lappend` dans la voie complexe, cumuls par blocs.
* *Cases par défaut* (question de l'utilisateur, 3 décembre) : le mode existe
  (`TCL_TYPES_COMPACT=1`, `::tcl::unsupported::compact on` : toute liste typée dont la
  disposition le permet, nombres canoniques seulement) et la suite y passe à l'identique.
  Freins : peu de types y entrent (scalaires de taille fixe ; `int` sans borne, chaînes, listes
  variables, dicts, sommes non) ; texte non canonique gardé en objets (sans `{-compact}`) ;
  éléments refaits à chaque lecture (texte refait pour `string match`, liste d'objets en plus
  si une extension demande tous les éléments : mémoire doublée) ; éléments notés. Mesuré
  (1 000 doubles) : foreach+format 520 → 447 µs, for+lindex 73 → 74, lsort -real 24 → 25,
  foreach+string match 50 → 55 ; mémoire ~56 Ko → 8 Ko. Proposition : le défaut pour les
  types qui le permettent, `{-compact}` restant le contrat (normaliser, refuser) ; à décider
  après une comparaison des exemples et des bancs dans les deux modes (code orienté chaînes).
* *Coût d'appel d'une procédure typée* (4 décembre, fait) : deux arguments `{cplx}` coûtaient
  ~0,36 µs (corps vide : 0,76 µs contre 0,40 non typé), presque tout dans `TclAnnotLabelOf`,
  qui refaisait la liste des notes de chaque argument pour y chercher une étiquette `{/v}` :
  une valeur réglée n'en a pas, elle sort tout de suite (0,56 µs). Puis la ligne droite
  avant la liaison, sur les mots de l'appel quand ils sont déjà du type de leur champ
  (`TclTypedProcStraightArgs`, patch `procs-avant-liaison.patch`), et le retour direct d'un
  produit de flottants (`SLFlatProduct`) : produit complexe 1,32 → 0,73 µs (Tcl ordinaire
  0,80). Reste : la déclaration des locales quand on lie (`DeclareField`, ~0,08 µs par
  argument).
* *Affectations de confort* (4 décembre, fait) : `x = E;` et `(p,q) = (E1, E2);` en ligne
  droite, un nom pour un nœud du graphe (`SLLet`, `SLLetCollect`) ; réaffectation permise,
  valeurs prises avant les noms. Refusés : un paramètre, un alias de `MOTIF = $param`, une
  valeur entière (`n = 2`) — on pourrait accepter une constante entière comme double là où
  l'arithmétique resterait flottante. Fuzz `fzlet` (local).
* *Procédures développées* (4 décembre, fait) : `[f ARG …]` recopiée dans le graphe de
  l'appelant (`SLCall`, valeurs `SLVal`, `SLValRef`, `SLWordVal`, `SLLetBind`), noms de motif
  sur des sous-structures (`alT`), retour `{double}` (direct, comme la liaison d'un
  `{double}`). Dépendances (`SLDep` : nom, espace de noms et commande tenus, époque)
  revérifiées à chaque appel par `SLGet`/`SLDepsOk` ; trace d'exécution sur `f` : le corps.
  Règles de type établies sur le corps (essais B1…G7 de t164) : valeur typée = type même du
  champ ; liste nue (partie de motif) = même forme en doubles simples ; place du tuple rendu
  = même forme (liste et produit se valent). Fuzz `fzinl` (local). Restent : un motif plus
  court que la valeur (`(A,B) = [cross …]` : le corps prend les premiers, ici refusé) ; les
  nœuds non lus sont calculés (on ne peut pas les retirer : une racine d'un négatif non lue
  fait échouer le corps) ; `SLDepsOk` cherche le nom à chaque appel quand l'espace de noms
  n'est pas celui du cadre.
* *Raccourci imbriqué `[( E )]`* (4 décembre, fait) : dans une expression, `Tcl_ParseExpr`
  rend un jeton `SUB_EXPR` **sans composant** (texte `[( … )]`) — le même code de jeton que
  le nœud intérieur à composants : remarque de l'utilisateur, à trancher pour la TIP (un type
  `TCL_TOKEN_EXPR_SUBST`, ou un `SUB_EXPR` qui garde l'arbre de l'expression) ; dans un mot de
  commande (`Tcl_ParseCommand` avec l'interpréteur), un composant `SUB_EXPR` ; dans un corps,
  la commande `[( E )]` (`SHShorthandCmd`). Les trois sont relus par `SHShorthand`
  (`Tcl_ParseExpr` du texte `( E )`) ; un argument calculé passe par `SHWhole` (défaut :
  `SHScalar`). t165 (r1–r7), fuzz `fzshort`, `fzinl2` (locaux).
* *`::tcl::expr::parse`, `format`, `literal`* (4 décembre, fait ; « tcl::expr ça me va
  bien ») : en C dans tclTypes.c (`CEParseTok` sur les jetons de `Tcl_ParseExpr`, `CEFormat`,
  `CELeafOk` : une feuille est une seule opérande protégée, vérifiée par `Tcl_ParseVarName`,
  `Tcl_ParseBraces`, `Tcl_ParseQuotedString`, un nombre, ou un nom nu à gauche de `=` / à droite
  de `is`). Feuille = son texte canonique (une liste d'un élément), comme dans le document.
  D'abord les nombres étaient normalisés (`0x10` → `16`) : faux, le fuzz l'a montré (`eq`,
  `ni`, une liste rendent le texte) ; un nombre garde son texte. Fuzz `fzce` (local) : 12 000
  expressions, aller-retour exact, même valeur. t167.
* *Le graphe de forme depuis l'arbre canonique* (4 décembre, fait) : `SHBuild` fait l'arbre
  canonique du corps (`CEParseTok`), puis `SHFromTree` (feuilles : `${x}`, `${x(chemin)}`,
  nombres, `"[f …]"`, `"[( E )]"`), `SHPatternTree`, `SHFlatSemi`, `SHFlatChain` ; les mots
  d'un appel passent aussi par l'arbre (`SHWord`). Partage : une table de hachage par la forme
  canonique (clé « instruction | sous-arbre » : un renommage suivant change le sens de `$s`) ;
  le graphe lié (`SLNodeGet`) a aussi sa table (clé de six entiers : opération, fonction,
  opérandes, constante), au lieu de la recherche linéaire. Les jetons ne servent plus qu'à
  faire l'arbre (`SHExpr`, `SHPattern` retirés). `CEParseTok` : noms nus dans un motif de
  `=` et à gauche de `is` (ils étaient mis entre accolades). Diagnostics sous forme canonique
  (t159, t165 revus). Mêmes comptes de ligne droite sur les fuzzers aux mêmes graines ;
  10×10 (1 900 opérations) : compilé en 15 ms.
  Coût mesuré ensuite (contre la version d'avant, au texte) : exécution identique au bruit
  près ; compilation d'abord ×5 (474 µs contre 83 µs par procédure d'inverse 3×3), le
  texte canonique refait à chaque nœud pour servir de clé. Ramenée à ×1,6–2,3 (140–200 µs
  contre 75–87 µs ; callgrind : `SHBuild` 33 M instructions contre 13 M pour 50 procédures)
  par des clés structurelles (`portée|B op|a|b`, `U`, `T|fils`, `F fn|a|b`, `L texte`, faites
  sans `Tcl_ObjPrintf`) et des textes faits au besoin (nœuds, motifs-tuples, instructions :
  seulement pour les diagnostics, depuis l'arbre gardé). Le gros corps 10×10 compile, lui,
  plus vite qu'avant (5–7 ms contre 15–22 ms : la recherche linéaire avait disparu). Reste
  surtout `CEParseTok` (un objet par nœud) et le découpage des listes de l'arbre.
* *`type map` lu par l'arbre canonique* (4 décembre, fait ; « Commence par aligner type map
  d'abord. Ensuite, ce qui m'intéresse le plus, c'est la vectorisation du graphe lui-même ») :
  l'ancienne lecture au texte (`MSkip`, `MPrimary` … `MExpr`, `MAssign`, `MSeq`, `MBAD`, les
  champs `p`, `badAt`, `stmts`) est retirée. `MParse(g, texte, stmts)` : `Tcl_ParseExpr`
  (interprète NULL), `CEParseTok`, puis `MFromTree` noeud par noeud vers le même `MProg`
  (feuilles `${x}` nom simple, nombre entier ou flottant, `"[( E )]"` relu comme E ; `{} op X`
  unaire ou fonction de `mapFuncs`, arguments par la chaîne de « , » ; `?` / `:` ; `=` et `;`
  avec stmts). Ses cinq usagers : le cache de `type map` (`MPGet`), les composantes d'un
  tuple, le prédicat numérique d'un type (`PredNumOf`), `MapExprPure` (le profil d'expr), le
  corps équivalent d'une boucle vectorisée. Le sous-ensemble est le même ; il s'y ajoute ce
  que l'ancien lexique refusait à tort : `${x}`, `[( E )]`, `Inf`, et toute écriture qu'expr
  lit (les priorités sont celles d'expr par construction). Le refus cite la partie fautive
  sous forme canonique (`MProg.badText` ; `near "foo(${y})"` au lieu de `near "foo($y))"`).
  `CEError` accepte un interprète NULL. t136 et t149 revus (t149 : les 74 écarts « connus »
  entre le profil et type map, `${x}` et Inf, tombent à 0) ; t168 (nouveau). Fuzz local
  `fzmap.tcl` (type map contre lmap/expr, blancs, parenthèses, raccourcis, opérateurs hors
  sous-ensemble) : 3 × 3 000, 0 écart, ~66 % dans le sous-ensemble contre ~37 % avant.
  **Écart ancien relevé, non corrigé** (aussi dans la version d'avant, mêmes comptes) : quand
  le corps peut rendre un opérande tel quel (`$c ? $x : 0x1F`) et que cet opérande n'est pas
  écrit canoniquement (`1e3` dans la liste, `0x1F` littéral), type map rend la valeur
  canonique (`1000.0`, `31`) là où lmap rend le texte (`1e3`, `0x1F`) : même valeur, autre
  écriture (0,5 à 1 % des expressions du fuzz). La voie des boucles vectorisées, elle,
  vérifie l'écriture (`asIs`).
* **Défaut de la TIP 759 corrigé** (trouvé et corrigé le 4 décembre, « Oui, corrige ce bug
  d'abord » ; antérieur, aussi dans la v18m du 3 décembre) : `ParseExpr` devinait le contexte
  de substitution `[( … )]` d'un mot (`ParseTokens`) d'après le texte : toute expression qui
  commençait par `[(` était lue comme cette mesure. `expr {[( $a + 1 )] * 2}` valait 6 au lieu
  de 12, `expr {[(1)] + 5}` 1, `expr {[(1)] + }` sans erreur ; `Tcl_ParseExpr` ne rendait pas
  de jetons. Patch `noyau/expr-raccourci-en-tete.patch` : le contexte est demandé
  (`PARSE_EXPR_INLINE`, bit de `parseOnly`) par une entrée interne, `TclParseExprInline`
  (tclInt.h), qu'appelle `ParseTokens` ; `Tcl_ParseExpr` et la compilation ne le devinent
  plus ; `TclCompileTokens` compile le jeton `[( … )]` entre ses crochets (comme
  `TclSubstTokens`), sans quoi il se recompilait lui-même sans fin. Tests du noyau complets :
  51 095, seuls les tests réseau de httpProxy échouent (environnement). t167 montre les cas.
* *Arbre canonique des expressions* (document de l'utilisateur, « Canonical expressions »,
  novembre 2026 ; décidé le 4 décembre) : `::tcl::expr::parse` et `::tcl::expr::format` en C,
  depuis l'arbre d'expr (les jetons de `Tcl_ParseExpr`, comme le graphe de forme), arbre de
  triplets `{L op R}`, `{{} - X}`, `{{} f ARGS}`, `{{} () ELEMENTS}`, `{C ? {A : B}}`, garantie
  d'aller-retour ; puis le graphe de forme fait depuis l'arbre canonique (partage par la forme
  canonique, table de hachage) ; puis `type map` ; la dérivation symbolique ensuite.
* *Procédures vectorisées* (4 décembre, fait) : voie `procs` de `TclVecEachloop` (la
  première), `VecProcLoop` : `lmap x $L {f ARG …}` (`VecPCallParse`, dans la case du corps ;
  `VecPCallForm` à la compilation : f doit être une procédure typée à ce moment). Éléments
  vérifiés comme la ligne droite avant la liaison (`SLWordCheck`), valeurs en objets lues à
  plat (`SLFlatten`), graphe par blocs de 32 (`SLNodesRunN` ; puissance et fonctions un
  élément à la fois par `SLNodesRun`), résultats par `SLResultObj` (commun avec `SLRun`).
  Variable de boucle : `VecPlainVar` ; variables lues : sans trace. Fuzz `fzvp` (local).
  Mesures : 1 000 matrices, `vonmises` (91 opérations) 7,6 ms → 0,49 ms ; petites
  procédures (cross, nrm, cmul) ×1,7 à ×2 : les objets (lire les éléments, faire les
  résultats) dominent. Pistes : `foreach … {lappend r [f …]}`, un pli (`max`, `+`) sur le
  résultat sans le faire en objets, plusieurs variables de boucle, une collection en cases
  lue directement (sans ses éléments en objets).
* *Le graphe du corps de lmap* (4 décembre, fait ; « lmap me semble tout indiqué. Son principe
  même est de travailler sur les vecteurs, mais éléments par éléments ») : voie `graph`
  (`VecGraphLoop`, priorité 3, avant `procs`). Le corps, une expression `( … )` ou une seule
  commande lue `([commande])`, passe par `SHBuild` (graphe de forme de l'arbre canonique) une
  fois par case (`VecSlot.graph`, `VecGraphParse` : noms lus `SH_REF`, au moins un `SH_CALL`,
  pas d'instruction, résultat un appel ou un nœud neuf `VecGraphFresh`, comme `MFresh`). À
  l'appel : une signature faite pour le corps (`TclTypedProcSigNs` sur `{T}a; {T}b …`, le
  retour posé à la main : celui de la procédure appelée, ou `double`), chaque nom lu un champ
  du type de sa valeur (`VecGraphTypeOf` : le nom du type d'une valeur réglée, `double` pour
  un flottant nu) ; programme par `SLCompileEx` (le graphe de forme donné ; `SLCompile` en
  est l'appel ordinaire), gardé pour la clé « types → retour » et la génération, refait si
  une procédure développée change (`SLDepsOk`). Puis comme `VecProcLoop` (éléments vérifiés
  par `SLWordCheck`, lecture à plat, `SLNodesRunN` par blocs de 32) ; résultat
  `SLResultObj` pour un appel, `Tcl_NewDoubleObj` sinon (comme expr) ; variables de boucle au
  dernier élément. `VecGraphForm` pour la compilation (chaque appel une procédure typée).
  `TCL_TYPE_NOGRAPH` ; `::tcl::unsupported::veclast` (la dernière voie qui a fait une boucle).
  Mesures (1 000 éléments, contre la même boucle sans vectorisation, chaque appel déjà en
  ligne droite) : `( [vonmises …] / $sy )` 1,2 ms → 0,51 ; `invariants [hooke [green $F] …]`
  2,7 → 0,54 ; `( [dot [cross $u $v] $w] * $k )` sur trois listes 1,8 → 0,24 ;
  `( [dot $u $v] + [dot $v $u] * [dot $u $u] )` 2,0 → 0,18 (partage). t169 (nouveau) ;
  formules.tcl : `chaine3`, `chaine4`. Fuzz local `fzgraph.tcl` (corps au hasard : appels,
  arithmétique, raccourcis, valeurs fixes, listes ordinaires, entiers, procédure non typée ;
  résultat, types des éléments, variables après) : 4 × 400, 0 écart, environ la moitié par
  le graphe. **Instructions** (même jour, « commence par l'affectation après la boucle ») :
  `VecGraphParse` admet `x = E;` et les motifs ; noms affectés (`SH_PNAME` des motifs,
  `VecGraphNames`) gardés dans `VecGraph.asg`, retirés des champs ; refus si un nom est lu
  (`SH_REF` de la valeur) dans son instruction ou avant (un pli). Résultat `$s` d'un nom
  affecté par un motif simple : la valeur de son instruction (appel ou nœud neuf). Variables :
  `VecGraphVarOk` (ni trace, ni tableau, ni `VAR_CONTRACT` ; `VAR_TYPED` par adoption admis :
  variable de boucle si le dernier élément est typé réglé — `VecGraphSetLoop` efface alors
  `VAR_TYPED` avant d'écrire, comme le foreach du bytecode —, nom affecté si son type est
  simple, `SLAllPlain`, sans prédicat ni représentation) ; une variable de boucle affectée :
  refus. Après les blocs et les variables de boucle, le corps est exécuté une fois
  (`Tcl_EvalObjEx`) sur le dernier élément : les noms affectés reçoivent exactement ce que le
  dernier tour leur donne ; un échec rend la main à la boucle ordinaire. t169 complété (s1 à
  s4), fuzz `fzgraph` : corps à instructions (renommage, motif `(a,b,c) = $u`, pli, variable
  de boucle affectée), variables déjà typées (adoption, `{double}s`) : 5 × 400, 0 écart.
  Mesures (1 000 éléments) : `( s = [dot $u $v]; $s*$s + $s )` 1,0 → 0,21 ms ; chaîne nommée
  `( E = [green $F]; S = [hooke …]; d = [invariants $S]; $d(3) / 250.0 )` 3,9 → 0,40 ms.
  **Boucles imbriquées** (même jour) : `VecGraphParse` reconnaît `lmap w1 $M1 ?w2 $M2 …?
  {corps}` (une commande, listes en `$nom`) ; `VecGraphBuild` fait le graphe du corps
  intérieur (sans exiger d'appel) ; `VecGraph.inVar/inList`. `VecGraphLoop` : listes
  intérieures lues une fois (ni variable de boucle, ni nom affecté, sans trace), mêmes
  longueurs m ; les voies sont les n × m paires (`ldim`, `VG_IDX` : l'indice extérieur
  L / m, intérieur L % m), le résultat regroupé par m ; après, le corps extérieur exécuté
  une fois sur le dernier élément (variables intérieures et affectées). Choix fait plutôt que
  de dérouler la boucle intérieure dans le graphe : aucune limite sur m, pas de renommage des
  variables dans le texte des appels ; on perd le partage, entre les lignes, de ce qui ne
  dépend que du point (à reprendre si un cas le demande). Mesures (1 000 points, rotation
  3×3) : `( [dot $row $p] )` 2,6 → 0,73 ms (les 3 000 résultats typés dominent) ;
  `( $row(0)*$p(0) + … )` 9,7 → 0,57 ms ; deux listes intérieures 5,3 → 0,78 ; une
  instruction dans le corps intérieur 2,9 → 0,46. t169 (n1 à n7), fuzz local `fznest2.tcl`
  (3 × 400, ~60 % par le graphe) : 0 écart. Limite : une matrice en liste nue (`{{…} {…}}`)
  n'a pas de type, la boucle ordinaire.
  **Mesure** (même jour, callgrind, rotation 3×3 sur 1 000 points) : le calcul du graphe
  (`SLNodesRunN`) 3–4 % ; fabrication des résultats 13–20 % et leur libération 15–22 % ;
  mise à plat des éléments 13–16 % (gaspillée : chaque paire remet à plat son point et sa
  ligne, une fois par élément distinct suffirait — en suspens) ; copie des entrées ~10 %.
  Le levier est le résultat, pas le calcul.
* *foreach et ses plis* (4 décembre, fait ; « je préfère qu'on en reste à nos arbres
  d'expression. Il faut bien que TIP 759 ait une petite prime… ») : `VecGraphParseFold`.
  `VGFoldRewrite` lit le corps sur l'arbre canonique (`VGFlatSemi`), reconnaît les plis
  (`s = $s + E`, `E + $s`, `*`, `min`/`max` à deux arguments, dans les deux ordres ; E ne
  nomme pas s, `VGMentions` par excès) et les remplace par `VGfK = E` ; la dernière partie,
  si c'est une expression, devient `VGe = X` (ses erreurs comptent) ou disparaît (la lecture
  d'un état) ; une expression au milieu, un état lu ou affecté ailleurs : refus ; le corps
  réécrit rend `VGf0` ou le tuple des VGfK (`SHTreeText`, entre parenthèses ; noms sans `_`,
  qu'expr refuse ; un corps qui emploie déjà `VGf`/`VGe` : refus). `VecGraphBuild` mode 2
  (pas de contrôle du résultat). `min`/`max` : E neuf (`VecGraphFresh`). Boucle : retour
  `double` ou `list(K).double`, `p->nleaf == nfold` ; états lus (`VecGraphVarOk`, `MNumOf` sur
  le contenu, entier ≤ 2⁵³, fini) ; plis appliqués en C dans l'ordre des voies (min : le
  premier opérande gagne à égalité ; état non fini : abandon) ; l'état d'avant le dernier
  tour retenu (`fprev`, `fprevWin` : -1, l'objet d'origine). Après : variables de boucle,
  états mis à l'avant-dernier, corps exécuté une fois ; un échec remet les états d'origine
  (`restore`). `VecGraphForm` et `VecGraphParse` prennent `isLmap` ; un corps lu pour l'autre
  boucle : `TCL_CONTINUE`. t170 (nouveau). Fuzz local `fzfold.tcl` (plis au hasard, états
  entiers, typés, à contrat, absents, non numériques, débordements) : 4 × 400, 0 écart par le
  graphe. **Écart préexistant relevé, non corrigé** (aussi avant v18n) : la voie des corps
  de la v18l (`typemap`) laisse à une variable de boucle qui parcourt une collection typée
  son dernier élément sans type (`type get $u` : vide au lieu de `v3`) ; ex. `foreach u $UT
  x $X {( s = $s - exp(-abs($x)) )}`.
  **Entiers (noté, en suspens)** : le graphe calcule en flottants ; un entier Tcl en diffère
  (division et modulo entiers, pas de débordement mais des grands entiers, écriture `5` et non
  `5.0`, type d'un nœud qui dépend des valeurs). Extension prévue : admettre une variable ou un
  élément entier dont chaque usage rencontre un flottant (opération dont l'autre opérande est
  flottant, paramètre `{double}` ; vérifié une fois sur le graphe, comme pour les constantes
  `SH_INT`) et dont la valeur reste dans ±2⁵³ (vérifié par élément). Un entier qui rencontre
  un entier : boucle ordinaire (un graphe entier, voies int64 et abandon au débordement,
  serait un autre chantier).
  **Pistes notées (4 décembre, discussion)** :
  - *Graphe de forme sur les jetons* : l'arbre canonique en listes (un objet par nœud) fait
    le coût de compilation ; l'analyseur d'expr rend déjà l'arbre à plat (jetons, préordre,
    `numComponents`). Un seul parcours normalisant des jetons (les choix de `CEParseTok` :
    nombres écrits, noms nus des motifs et de `is`, littéraux) et deux constructeurs : les
    listes (`::tcl::expr::parse`, l'extérieur) et le graphe de forme (l'intérieur, sans
    objet). La greffe n'en dépend pas (elle transplante le graphe ; clés structurelles) ; le
    texte canonique d'un nœud (diagnostics) refait au besoin depuis le texte du corps.
  - *Types récursifs* : la forme à plat (`<**>`, `<*>` puis les plis) marche déjà (ordre
    des additions différent d'une récursion : au programmeur de choisir) ; la récursion
    remontante vectorisée niveau par niveau (nœuds rangés par hauteur, graphe du corps,
    l'appel récursif lu dans les résultats déjà faits ; variantes : un graphe par variante ;
    enfants en nombre variable : un pli par nœud) ; le fond : des arbres typés à plat, sur
    le modèle des jetons (préordre, taille de sous-arbre : `<**>` est une tranche, le
    parcours à l'envers est un ordre remontant sûr ; une colonne par champ, un code de
    variante), du ressort de la TIP 764.
  **Étape 1 faite (4 décembre, soir) : les petits bugs.** (a) `type map` et l'écriture : un
  corps qui peut rendre un opérande tel quel (`asIs = !MFresh(root)`) exige que chaque nombre
  lu soit écrit comme un résultat (`MCanonText`), aux lectures élément par élément, valeurs
  fixes, état du cumul, et par blocs (`TypeMapGather` reçoit `asIs`) ; sinon expr pour cet
  élément. Une constante mal écrite (`MProg.rawConst` : `0x1F`, `1e3`) dans un tel corps :
  tout par expr. Le résultat d'expr n'entre en cases que s'il est écrit comme un résultat.
  `MCanonText` rend 0 pour une valeur typée (rendue telle quelle, elle garde son type : la
  voie `script`, `min(2, $s)` avec s typé). (b) La variable de boucle d'une collection typée
  sort typée de type map et de la voie `typemap` (`MapPair.coll`, `MapLoopElem` :
  `TclAnnotElemLike(coll, e, 1)`, comme foreach), aux trois écritures. (c) Boucles imbriquées :
  une mise à plat par élément distinct (l'intérieure une fois pour toutes, l'extérieure par
  bloc), les entrées fixes lues une fois (`invIn`) : `SLFlatten` 62 M → 11 M instructions,
  rotation `dot` 0,73 → 0,66 ms, arithmétique 0,57 → 0,46 ms. t171 (nouveau). `fzmap` prend
  désormais la boucle ordinaire pour référence (l'écriture d'un opérande dépend de la forme
  de l'expression, `expr {$x}` canonise, `!$y ? $x : -3 && 2 || $y` non) : 0 écart.
  **Étape 2 faite (5 décembre) : la compaction de l'arbre canonique.** `CETree` : un bloc,
  des nœuds en préordre (`CTNode {kind, size, off, len}` : `CT_LEAF` texte, `CT_EMPTY`,
  `CT_BIN {L op R}`, `CT_PRE {{} op X}` ; `size` le nombre de descendants, comme
  `numComponents`) et un réservoir de texte ; `CT_L`, `CT_R`, `CT_X`, `CT_NEXT`, `CTIsOp`.
  Un seul parcours normalisant des jetons, `CTParse` (les choix de l'ancien `CEParseTok`,
  à l'identique : nombres écrits — `CEIsNumber` par `Tcl_GetNumber` sur une copie terminée,
  sans objet —, noms nus des motifs et de `is`, littéraux par `CELiteralW` qui écrit par une
  fonction : `CELiteral` en est l'appel sur un objet). `CTToList` rend la forme en listes
  (`CEParseTok` n'est plus que `CTParse` puis `CTToList` : `::tcl::expr::parse`, `format`,
  `VGFoldRewrite`) ; identité vérifiée sur 60 000 expressions (parse, format, erreurs)
  contre la version de la veille. Lisent le bloc directement : le graphe de forme (`SHBuild`,
  `SHFromCT`, `SHPatternCT`, `SHFlatSemiCT`, `SHFlatChainCT`, `SHShorthand`, `SHWord` ; un
  nœud garde `ct`/`ti` et une instruction `stmtCT`/`stmtTi` pour sa forme au besoin,
  `SHCTText`) et type map (`MFromCT`, `MFromText` par `CTOfText`). Clés de partage en chaîne
  C (`Tcl_DString`, `SHKeyInt` au lieu de `snprintf`). Mesures (callgrind, 50 procédures
  d'inverse 3×3) : `SHBuild` 33,5 M → 14,8 M instructions (13,1 M avant l'arbre canonique ;
  dont 6,6 M pour `Tcl_ParseExpr` lui-même, que l'ancienne lecture au texte n'appelait pas) ;
  programme entier 84,9 M → 66,2 M (63,9 M avant). Temps : une procédure d'inverse 72–89 µs
  (hier 103–155, avant l'arbre 55–59) ; le corps 10×10 (1 900 opérations) 2,0–2,6 ms (hier
  3,7–5,5, avant 10,7–11,2). Reste possible : reprendre l'analyse que fait déjà le
  compilateur du corps au lieu de rappeler `Tcl_ParseExpr`.
  **Plan arrêté (4 décembre, soir)** : 1. les petits bugs (écriture de `type map`, type perdu
  par la voie `typemap`, mise à plat en double des boucles imbriquées) ; 2. la compaction de
  l'arbre canonique (un parcours normalisant des jetons, un bloc à plat ; la forme en listes
  à la demande) ; 3. la mise au propre (découpage de `tclTypes.c` : types binaires, ligne
  droite et vectorisation, arbre canonique… ; inventaire et découpage en TIP : 764 sur 9.1,
  le lot 759 avec l'arbre canonique en TIP propre, 772, une TIP des optimisations) ; 4. le
  type `parse` (ce que rend `Tcl_ParseCommand` : jetons à plat, étendues dans le texte
  source, forme en liste à la TclPro `{type {début longueur} {sous-jetons}}`, type récursif
  764 à représentation native, `[…]` analysé à la demande ; `::tcl::parse command|script|
  expr|varname|braces|quoted`) ; 5. `rewrite` (le rêve : substituer seulement ce qui est
  désigné — variables `-values` citées selon le contexte, en entrant dans les corps grâce à
  une table extensible des arguments-scripts et arguments-expressions ; commandes
  `-rename`, `-eval`, `-inline` hygiénique ; formes d'expressions par règles à trous sur
  l'arbre canonique `{pow(?a, 2)} {?a * ?a}` ; données et code distincts ; spécialiser,
  c'est préparer le déroulement et le graphe).
  Pas encore : un résultat tuple `( a, b )` (une liste nue), foreach avec cumul, les boucles
  imbriquées
  de taille fixe (déroulées dans le graphe), un entier lu (`$k` = 3).
* *Le graphe de forme vient de l'analyseur d'expr* (4 décembre, fait) : à la compilation
  du corps (`TclSetByteCodeFromAny`, ou la branche TIP 759 de `TclCompileScript`), patch
  `procs-graphe-forme.patch`, `TclTypedProcShapeAux` fait le graphe de forme (`SLShape` :
  `SHBuild`, `SHExpr`, `SHCall`, `SHPattern`, sur les jetons de `Tcl_ParseExpr` et, pour les
  mots d'un appel, de `Tcl_ParseCommand`) et le range en AuxData (`slShapeAuxType`). La
  liaison typée (`SLCompile` : `SHAssign`, `SHLet`, `SHMatch`, `SHScalar`, `SHWhole`) le
  parcourt. Le frontal textuel (`SLSplit`, `SLPattern`, `SLExprNode` et la substitution
  `$slP`, `MExpr` pour la ligne droite…) est retiré, après comparaison des deux frontaux sur
  la suite et les six fuzzers (mêmes rapports `straight`, au texte des morceaux près).
  Corrigé au passage : un corps entouré de blancs (`\n    ( … )\n`), que le corps lui-même
  refuse (`invalid command name "("`), était accepté par la lecture du texte. Une procédure
  développée ou interrogée par `straight` est compilée au besoin (`SLProcCompiled`). Reste
  possible : `type map` et la vectorisation sur ce même graphe (encore `MExpr`).
* *Correction* (4 décembre) : la ligne droite avant la liaison (livrée le matin même) ne
  vérifiait que les arguments lus par le calcul ; un argument non lu d'un autre type (ou
  `x` pour un `{double}`) n'échouait pas. Chaque mot est maintenant vérifié (t164).
* *Sous-expressions communes entre les feuilles* (4 décembre, fait) : un seul graphe de nœuds
  pour toutes les feuilles (`SLNodeGet`, `SLNodeOf`, `SLNodesRun`), `+` et `*` aux opérandes
  rangés ; l'inverse 3×3 passe de ~160 à 42 opérations (1,66 → 0,85 µs). Recherche linéaire
  des nœuds à la compilation (une table de hachage si des corps de milliers de nœuds
  apparaissent). Pas d'associativité ni de factorisation (changeraient les arrondis).
* *Procédures typées enchaînées hors ligne droite* : la chaîne F → E → S → von Mises sur
  1 000 points coûte 17,4 ms typée sans ligne droite contre 7,9 ms en Tcl ordinaire (le
  retour typé puis la relecture de chaque matrice) ; 6,2 ms en ligne droite.
* *Mode de test « cases »* : c'est `TCL_TYPES_COMPACT=1` qui range automatiquement les listes
  typées en cases ; `=0` est le défaut (les passages notés « `TCL_TYPES_COMPACT=0` » plus haut
  testaient donc le défaut). Repassé le 3 décembre avec `=1` contre la v18m du matin : seuls
  t156, t157, t160 diffèrent (attendu), sans écart de résultat.

**Pour la TIP 772 (affectation par tuples), noté le 4 décembre 2026.** Idées venues des
formules en ligne droite (`exemples/ligne_droite/formules.tcl`), du ressort de la TIP 772 et
non de la TIP 764 :
* *Nommer à la fois une sous-structure et ses éléments* : `(r0:(a,b,c), r1:(d,e,f), r2) = $m`
  (syntaxe à concevoir ; `nom:(motif)` semble bien) : `r0` la ligne, `a b c` ses éléments.
* *Affecter un résultat intermédiaire* : reconnu en ligne droite pour les formes existantes
  (`det = …;`, `(p,q) = (…, …);`), comme un renommage (TIP 764, fait le 4 décembre) ; la
  syntaxe des tuples elle-même (motifs nommés, valeurs tuples calculées) reste à la TIP 772.
* *Formules du livre en procédures*, développées dans le corps qui les appelle (`[cross $u $v]`,
  `dot`, `det2`) : l'équivalent des opérateurs utilisateur `\cross` de la TIP 759.
Exemple visé, l'inverse 3×3 par les produits vectoriels des lignes (~41 opérations au lieu
de ~160) :

    proc {mat3}inv3 {{mat3}m} {( (r0:(a,b,c), r1, r2) = $m;
        ((A,B,C), (D,E,F), (G,H,I)) = ([cross $r1 $r2], [cross $r2 $r0], [cross $r0 $r1]);
        det = $a*$A + $b*$B + $c*$C;
        (($A/$det, $D/$det, $G/$det), ($B/$det, $E/$det, $H/$det), ($C/$det, $F/$det, $I/$det)) )}

**Ballet céleste (à garder en tête, 21 novembre 2026).** Faire de la démonstration
Terre-Lune (`earthmoon.tcl`, matrices 4×4, opérateurs utilisateur `\name`) une application
à part entière, et un point d'entrée de Tcl dans l'enseignement, à plusieurs niveaux. Il
faut pour cela un Tcl qui porte **à la fois la TIP 759 et la TIP 764**. Écart à combler : la
TIP 759 (branche `tip-759h-tcl91-user-op`) est sur Tcl **9.1.1**, l'arbre de typeparse sur
Tcl **9.0.5** ; les deux touchent l'analyseur (`tclParse.c`, `tclCompExpr.c`, `tclCompile.c`),
on attend des conflits. Pistes laissées avec la démo : quaternions et caméra en slerp,
opérateurs mixtes vecteur/scalaire, opérateurs `cproc` typés par la TIP 764.

## 6. Pour reprendre

Joindre `typeparse.zip` (dernière version) et ce fichier. Dire ce qui a été fait depuis
(résultat de `maj.sh`, modifications locales), puis le point du planning à traiter.

## 22/11 — crible d'Ératosthène : performances (corrigé en v17l, 23/11 ; voir plus haut)

Mesures (`/tmp/crible/b.tcl`, tclsh typeparse v17k), N = 100 000 :

| variante | temps |
|---|---|
| liste ordinaire + `lset` | 19 ms |
| `bitarray(1000000)` + `set b($j) 1` | 1 482 ms (×75) |
| `list.bitarray(64)` + `set L(w.b) 1` | 1 034 ms (×50) |
| `{-compact} list.int(u,8)` + `lset` | quadratique : 932 ms à N = 2 000, 13 s à N = 8 000 |

* L'écriture d'un bit d'un grand `bitarray` coûte O(n) (le grand entier est
  recopié à chaque écriture, même non partagé).
* `lset` sur une liste compacte semble repasser par la forme ordinaire à chaque
  écriture : O(n) par écriture, O(n²) en tout. Une écriture en place (valeur non
  partagée) devrait être O(1).
* `bitarray` n'est pas admis dans une liste compacte, et sa largeur est bornée à
  1 000 000.
* `set {list.T}v` prend les éléments en arguments (`{*}[lrepeat …]`), et
  l'annotation d'un `set` n'est lue que littérale (`set "{bitarray($W)}b"` ne
  type pas).

* **Étape 2 (17 décembre)** : les marques déclarées. `{{T}(marques)}nom`, `{(marques)}nom`, adverbes
  sur le nom ; `TclMarksStrip`, `TclMarksApply`, `CheckPerPos`, `ParamMarkFromFrame`,
  `TclNoteLeaves` ; patch `marques-proc` ; t189. Limites : méthodes, lambdas, signatures à options,
  arbre des marques.

* **Méthodes et lambdas (17 décembre)** : `markSpec` dans `Proc` ; `TclMarksCheckBinding` à la
  liaison ; l'objet et `next` passent la vérification avant l'appel ; `ParamMarkFromFrame` lit la
  `Proc` (2 mots pour une méthode ou une lambda) ; t189 complété ; t143 : les lambdas déclarent
  les étiquettes qu'elles relaient ; patch `marques-methodes`.

* **Étape 3 (17 décembre)** : une liste fait des données (EDIAS / ECIAL). `list` (any 2),
  `linsert`/`lreplace` (3), `lappend`/`lset` (4) refusent une signification enregistrée sauf sur un
  appel ; `DataHolderAdmits`. t190 ; t173, t174 passent par `call` ; t182 montre les refus. Trou
  connu : `list … {*}$args` compilé en ligne (à combler dans le bytecode si l'utilisateur le veut).

* **Trou de l'étape 3 comblé (17 décembre)** : `INST_LIST`, `INST_LIST_CONCAT`, `INST_LREPLACE4`
  vérifient les marques (`TclAnyWordEnvelope`, `TclDataMarkCheck`) ; patch `liste-donnees` ;
  t190 complété.

* **Étape 4 (17 décembre)** : `{dict.T}args` (paires, `restDict`) ; `keys.(…)`, `values.(…)`
  (`MarksSplitSub`, `restKeys`, `restValues`, parité dans `CheckPerPos`) ; t191. Pas de patch du
  cœur.

* **Étape 5 (17 décembre)** : `%` = motif glob (registre, `TclPatternSigns`, `TclMeaningMatch`,
  `lsearch`, `switch`, `mark match`) ; `exec {%}motif` développe les noms de fichiers (aucun :
  erreur ; lecture stricte forcée) ; la variable de `cmd` devient `{%%}NOM` ; l'arbre des marques :
  déclaration `<<.(~,eq,%)` (gardée en `nom#sub#<<`), appel `{<<(%)}` (la forme qualifiée
  existante), vérifié par `CheckSubMarks` dans `CheckPerPos` ; patch `motif-glob` (`tclCmdIL.c`,
  `tclIOCmd.c`, `tclPipe.c`, `win/tclWinPipe.c`, `exec.test`) ; t192 ; t173, t176 (`{zz}`), t179
  (`{%%}`). Plan en cinq étapes terminé. Suite : brouillon de la TIP 1 (anglais).

* **Liste chaînée (17 décembre, question de l'utilisateur)** : un type récursif bâti cellule
  par cellule était cubique (4000 cellules : des minutes). Trois causes : la queue déjà typée
  revérifiée en entier ; la garde de récursion comparait les textes de tous les ancêtres ; le
  littéral "fin" écrivait le texte de la queue pour le comparer. Corrigé : `TclAnnotCertified`
  (une valeur typée sans note est un certificat) au début de `TclTypeValidateG` ; la garde
  compare les longueurs d'abord ; `TclTypeVariantAccepts` compare d'abord les longueurs de
  liste. Linéaire (4000 : 10 ms). Pas de patch du cœur. t193 ; `exemples/linklist/`.

* **Étiquettes {/variante/champ} (17 décembre)** : `set {S}x {/v/f}a {/v/g}b` construit la
  variante produit `v` (comme `set {S/v}x {/f}a {/g}b`) ; avant, les étiquettes restaient dans
  les champs (valeur impossible à ranger : « local annotation … cannot be stored »). Deux
  variantes, ou un champ inconnu : refusé. `tclTypedVar.c` ; t194. Discussion en cours : les
  listes à pointeurs (liens `var`), voir la réponse sur la page du wiki « linked lists ».

* **Le pointeur (17 décembre)** : le nom canonique d'un lien `var` vers un scalaire d'espace de
  noms garde la variable résolue (type d'objet `varpointer` : `Var *` retenu par
  `VarHashRefCount`, l'interpréteur) ; `TclVarRefGetObj` lit par `TclPtrGetVarIdx` (traces
  gardées), relit le nom si la variable est morte (`VAR_DEAD_HASH`) ou l'interpréteur autre.
  Suivre un lien : 2 150 → 135 instructions ; une marche de 2 000 cellules 0,75 → 0,58 µs par
  pas. Le reste : la lecture par chemin (`PathRead`, ~46 %) et `$v ne "Fin"` qui écrit le texte
  de la cellule (~22 %). `TCL_TYPE_NOVARPTR=1` pour comparer. t195 (identique avec et sans).
  Locales et éléments de tableau : par le nom. `tclVarRef.c`, `tclTypePath.c` (`DerefSlot`).

* **Le lien {&} (17 décembre)** : préfixe du parseur, « l'adresse de ce que $MOT lirait » ;
  `::tcl::link`, `TclLinkWord` ; rattacher en rangeant un lien dans un champ lien (`SetIn`) ;
  chaîne nue de la forme d'un lien refusée. Patch `lien` (`tcl.h`, `tclParse.c`,
  `tclCompile.c`, `tclTest.c`, `parse.test`). t196 ; t182 : `call "&"exec`.
  `exemples/linklist/pointeurs.tcl` (arène, insertAfter/removeAfter). Suite possible :
  `{|<}` gagnerait la même règle du mot de commande ; le test de fin `$v ne "Fin"` coûteux.

* **Comparaisons (17 décembre)** : `exemples/linklist/comparaison.tcl N` (liste Tcl, classique
  à tableaux, cellules-variables non typées, pointeurs typés, valeur typée). Trouvé : `$c ne
  "fin"` sur une liste chaînée EN VALEUR écrit le texte de toute la queue à chaque pas
  (quadratique) : `linklist.tcl` teste `c is linkCell/fin`. `x is T` : le nom canonique calculé
  une fois (trois fois avant), `snprintf` au lieu d'`AppendPrintf` dans `TclVarRefCanon`
  (1,9 → 0,7 µs). Piste : compiler `is` ; un `eq`/`ne` du cœur qui ne génère pas le texte d'une
  liste de 2+ éléments comparée à un mot sans blanc.

* **type unfold (17 décembre, TIP 6)** : `type unfold VALEUR CHEMIN ?PROJECTION?` dans
  `tclTypeCmd.c` ; voie rapide (`champ`, `variante.champ` : case lue directement, lien par
  `TclVarRefGetObj`, variante sans revalider) ; sinon `TclTypePathRead`. Cycle : Brent sur les
  contenus atteints par un lien (retenus) ; voie lente bornée à 2^24 pas. Projection : le
  contenu nu. 10 000 cellules : pointeurs 10 ms → 0,68 ms ; valeur 15 ms → 0,57 ms. Trouvé :
  `upvar 0 $lien L` effaçait le type du lien (l'objet nom recevait l'analyse de la recherche) :
  patch `nom-annote` (`tclVar.c`) ; t147 : la « limite » du nom de variable est levée. t197.

* **v18n (17 décembre, « tout ça dans l'ordre »)** : `{|<}` jamais sur le mot de commande
  (patch `deplacer-mot`, parse-30.4) ; `x is S/v` lit la variable directement quand elle tient
  une valeur de S (0,7 → 0,18 µs) ; `type fold S/v NEXT ITEMS TAIL ?-into NS?` (l'inverse
  d'unfold, en C ; `-into` : cellules-variables typées, `TclTypedVarDeclare`, liens par
  `TclLinkWord`) ; `plist prepend`/`insertAfter` acceptent plusieurs données ; `linklist::Fold`
  par `type fold` (insertion au milieu, 10 000 : 16 ms → 7 ms). t198. Puis : brouillon TIP 1.

* **Brouillon de la TIP 1 (17 décembre)** : `doc/TIP-annotations.md` (anglais), sur le modèle de
  `doc/TIP-code.md` : syntaxe, trois sortes de têtes, livraison et règle stricte, registre,
  cas (motifs, `uplevel`, `puts`, `exec`, ensembles), notes, marques des procédures, EDIAS/ECIAL,
  `{|<}` et `{&}`, interface C ; compatibilité, implantation (liste des patchs), alternatives
  écartées, questions ouvertes. Exemples vérifiés sur l'arbre. Corrigé au passage dans la note
  de conception (§ 4 bis) : `puts {>@}stderr …` (`{>}` est un fichier, comme pour `exec`).

* **Arènes (17 décembre)** : `type sweep ARÈNE RACINES` (`tclTypeCmd.c` : marquage en suivant
  les liens à toute profondeur, `SweepVisit` ; balayage des variables typées non atteintes de
  l'arène ; liens hors arène non suivis ; l'espace global refusé). `exemples/graphe/` : une
  classe `Graph` dont l'arène est l'espace de l'objet (`destroy` libère tout ; `sweep` depuis
  les racines, cycles compris). t199. Remarque : `lappend A(edges) 42` dans une liste de liens
  range `::42` (un nom, comme `var`) ; la règle « rattacher exige un lien typé » ne vaut que
  pour une case lien simple : à trancher.

* **Exemple des vols (17 décembre)** : `exemples/vols/` (classe `Network`, arène = l'objet ;
  `airport`, `aircraft`, `flight` liés par `var` ; rotation par `{list.var.flight}next`, 0 ou 1
  lien, faute de somme optionnelle disjointe ; `insertAfter` vérifié (même avion, escale,
  30 min) ; `cancel` puis `sweep` ; itinéraire au plus tôt sur la forme aplatie, en dicts).
  t200. Remarques : une somme `"none" | {var.T}to` est refusée (non disjointe : `none` peut
  être un nom de variable) ; `opt(T)` n'est pas défini par défaut ; types mutuellement
  récursifs (aéroport ↔ vol) impossibles sans déclaration en avant.

* **Feuille de calcul en arène (17 décembre)** : `exemples/feuille/` (classe `Sheet` : cases
  `sheetcell` typées dont `uses` sont les liens vers les cases lues, tirés des `$noms` des
  expressions ; valeurs dans l'espace `v` ; recalcul par tri topologique (Kahn), cycle refusé et
  la case remise ; `unused`, `prune` par `type sweep`, `dot`). `poutre.tcl` : prédim, section
  retenue (b arrondi au pas), classification (âme fléchie, console), Mc,Rd selon la classe,
  Vpl,Rd, interaction ρ, flèche ; valeurs fictives (S275, 7,5 m). Vérifié en local sur
  l'exercice de l'utilisateur (non livré) : b = 280, Wpl = 1 703 200 mm³, Mc,Rd = 400 kN·m.
  t201. Le cours et le classeur de l'utilisateur ne vont jamais dans l'archive.
