# Formules des livres, en ligne droite

`tclsh formules.tcl` : chaque formule est écrite deux fois, avec les mêmes opérations dans le
même ordre — une procédure typée dont le corps est un tuple (paramètres recueillis par
affectation par tuples), et la même chose en Tcl ordinaire (`lassign`, `expr`, `list`).
Les résultats doivent être égaux au bit près (`=`), puis on compare les temps : Tcl ordinaire,
procédure typée sans ligne droite (`TCL_TYPE_NOSTRAIGHT=1`), procédure typée en ligne droite.

Mesuré le 4 décembre 2026 (v18m, Linux, -O2) : ligne droite avant la liaison, calculs partagés
entre les feuilles, procédures développées (`ops` : les opérations calculées,
`::tcl::unsupported::straight`) :

| formule                            | ordinaire | typé    | ligne droite | gain | ops |
|------------------------------------|----------:|--------:|-------------:|-----:|----:|
| complexes : produit                | 0,73 µs   | 1,43 µs | 0,59 µs      | ×1,2 |   6 |
| complexes : quotient               | 0,96 µs   | 1,63 µs | 0,64 µs      | ×1,5 |  11 |
| quaternions : produit de Hamilton  | 1,49 µs   | 2,65 µs | 0,67 µs      | ×2,2 |  28 |
| quaternion → matrice de rotation   | 2,02 µs   | 3,18 µs | 0,58 µs      | ×3,5 |  30 |
| matrice 3×3 : inverse (comatrice)  | 2,63 µs   | 8,32 µs | 0,69 µs      | ×3,8 |  42 |
| inverse, `det = …;` nommé          | 2,64 µs   | 4,66 µs | 0,69 µs      | ×3,8 |  42 |
| inverse, `[cross]` et `[dot]`      | 4,77 µs   | 17,9 µs | 0,65 µs      | ×7,3 |  41 |
| solide : déformation de Green      | 2,71 µs   | 4,84 µs | 0,67 µs      | ×4,1 |  39 |
| solide : loi de Hooke              | 1,96 µs   | 4,69 µs | 0,77 µs      | ×2,5 |  16 |
| solide : invariants, von Mises     | 2,26 µs   | 4,20 µs | 0,69 µs      | ×3,3 |  42 |
| 1 000 points F → E → S → von Mises | 7,01 ms   | 15,8 ms | 3,98 ms      | ×1,8 |     |
| … en une procédure (développées)   | 7,01 ms   |         | 2,67 ms      | ×2,6 |  91 |
| … vectorisée, `lmap F $FT {vonmises $F …}` | 7,61 ms | | 0,49 ms | ×15,6 | 91 |

L'inverse est écrit comme dans le livre, le déterminant répété dans les 9 éléments : il n'est
calculé qu'une fois (42 opérations au lieu d'environ 160). Écrit avec `det = …;`, un renommage reconnu en ligne
droite, il fait les mêmes 42 opérations (le corps ordinaire, lui, y gagne : 8,3 → 4,7 µs).

Quand les arguments sont déjà typés (ici `set {cplx}Z …`, ou le retour d'une autre procédure
typée), la ligne droite les lit dans les mots de l'appel, sans créer de locale ; un retour
`{cplx}` est fait directement. La colonne « typé » (ligne droite éteinte) montre ce que coûte
le corps ordinaire d'une procédure typée : vérifier, ranger, relire.

`inv3x` écrit l'inverse avec la formule vectorielle (les cofacteurs sont des produits
vectoriels des lignes) ; `cross` et `dot` sont des procédures typées, développées dans la
ligne droite de `inv3x` : 41 opérations, sans appel. La version ordinaire, qui appelle
`cross_tcl` et `dot_tcl`, coûte presque deux fois l’écriture à plat (4,8 µs). `vonmises` compose
`green`, `hooke` et `invariants` en une procédure : une ligne droite de 91 opérations par
point.

`chaine2` vectorise la même chaîne : `lmap F $FT {vonmises $F $lambda $mu}` sur une collection
typée de matrices (`list.mat3`) ; le graphe de `vonmises` est calculé par blocs de 32 points,
sans appel par point. Faire la collection typée coûte, une fois, 0,59 ms : même en la comptant,
×7 sur le Tcl ordinaire.

`chaine3` et `chaine4` (v18n) : le corps de `lmap` est lui-même un graphe. `chaine3` divise par
une valeur lue une fois (`lmap F $FT {( [vonmises $F $lambda $mu] / $sy )}`) ; `chaine4` écrit
toute la chaîne dans le corps, sans procédure qui l’enveloppe
(`lmap F $FT {invariants [hooke [green $F] $lambda $mu]}`) : les trois procédures y sont
développées, et le graphe tourne par blocs. 0,51 ms et 0,54 ms pour 1 000 points, contre 1,2 ms
et 2,7 ms pour la même boucle sans vectorisation (chaque appel déjà en ligne droite).
