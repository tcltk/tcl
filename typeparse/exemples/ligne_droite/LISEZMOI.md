# Formules des livres, en ligne droite

`tclsh formules.tcl` : chaque formule est écrite deux fois, avec les mêmes opérations dans le
même ordre — une procédure typée dont le corps est un tuple (paramètres recueillis par
affectation par tuples), et la même chose en Tcl ordinaire (`lassign`, `expr`, `list`).
Les résultats doivent être égaux au bit près (`=`), puis on compare les temps : Tcl ordinaire,
procédure typée sans ligne droite (`TCL_TYPE_NOSTRAIGHT=1`), procédure typée en ligne droite.

Mesuré le 4 décembre 2026 (v18m, Linux, -O2), ligne droite avant la liaison et sous-expressions
partagées entre les feuilles (`ops` : les opérations calculées, `::tcl::unsupported::straight`) :

| formule                            | ordinaire | typé    | ligne droite | gain | ops |
|------------------------------------|----------:|--------:|-------------:|-----:|----:|
| complexes : produit                | 0,80 µs   | 1,49 µs | 0,68 µs      | ×1,2 |   6 |
| complexes : quotient               | 1,08 µs   | 1,78 µs | 0,71 µs      | ×1,5 |  11 |
| quaternions : produit de Hamilton  | 1,69 µs   | 2,91 µs | 0,82 µs      | ×2,1 |  28 |
| quaternion → matrice de rotation   | 2,22 µs   | 3,29 µs | 0,63 µs      | ×3,5 |  30 |
| matrice 3×3 : inverse (comatrice)  | 2,73 µs   | 8,62 µs | 0,85 µs      | ×3,2 |  42 |
| inverse, `det = …;` nommé          | 2,73 µs   | 4,79 µs | 0,83 µs      | ×3,3 |  42 |
| solide : déformation de Green      | 2,97 µs   | 4,99 µs | 0,85 µs      | ×3,5 |  39 |
| solide : loi de Hooke              | 2,09 µs   | 5,01 µs | 0,93 µs      | ×2,2 |  16 |
| solide : invariants, von Mises     | 2,42 µs   | 4,29 µs | 0,84 µs      | ×2,9 |  42 |
| 1 000 points F → E → S → von Mises | 7,74 ms   | 18,2 ms | 4,60 ms      | ×1,7 |     |

L'inverse est écrit comme dans le livre, le déterminant répété dans les 9 éléments : il n'est
calculé qu'une fois (42 opérations au lieu d'environ 160). Écrit avec `det = …;`, un renommage reconnu en ligne
droite, il fait les mêmes 42 opérations (le corps ordinaire, lui, y gagne : 8,6 → 4,8 µs).

Quand les arguments sont déjà typés (ici `set {cplx}Z …`, ou le retour d'une autre procédure
typée), la ligne droite les lit dans les mots de l'appel, sans créer de locale ; un retour
`{cplx}` est fait directement. La colonne « typé » (ligne droite éteinte) montre ce que coûte
le corps ordinaire d'une procédure typée : vérifier, ranger, relire.
