# Formules des livres, en ligne droite

`tclsh formules.tcl` : chaque formule est écrite deux fois, avec les mêmes opérations dans le
même ordre — une procédure typée dont le corps est un tuple (paramètres recueillis par
affectation par tuples), et la même chose en Tcl ordinaire (`lassign`, `expr`, `list`).
Les résultats doivent être égaux au bit près (`=`), puis on compare les temps : Tcl ordinaire,
procédure typée sans ligne droite (`TCL_TYPE_NOSTRAIGHT=1`), procédure typée en ligne droite.

Mesuré le 4 décembre 2026 (v18m, Linux, -O2), après la ligne droite avant la liaison :

| formule                            | ordinaire | typé    | ligne droite | gain |
|------------------------------------|----------:|--------:|-------------:|-----:|
| complexes : produit                | 0,80 µs   | 1,53 µs | 0,73 µs      | ×1,1 |
| complexes : quotient               | 1,06 µs   | 1,79 µs | 0,76 µs      | ×1,4 |
| quaternions : produit de Hamilton  | 1,68 µs   | 2,90 µs | 0,93 µs      | ×1,8 |
| quaternion → matrice de rotation   | 2,17 µs   | 3,35 µs | 0,83 µs      | ×2,6 |
| matrice 3×3 : inverse (comatrice)  | 2,73 µs   | 8,46 µs | 1,66 µs      | ×1,6 |
| solide : déformation de Green      | 2,96 µs   | 4,93 µs | 1,12 µs      | ×2,6 |
| solide : loi de Hooke              | 2,08 µs   | 4,98 µs | 1,13 µs      | ×1,8 |
| solide : invariants, von Mises     | 2,44 µs   | 4,24 µs | 1,00 µs      | ×2,4 |
| 1 000 points F → E → S → von Mises | 7,40 ms   | 17,2 ms | 5,15 ms      | ×1,4 |

Quand les arguments sont déjà typés (ici `set {cplx}Z …`, ou le retour d'une autre procédure
typée), la ligne droite les lit dans les mots de l'appel, sans créer de locale ; un retour
`{cplx}` est fait directement. La colonne « typé » (ligne droite éteinte) montre ce que coûte
le corps ordinaire d'une procédure typée : vérifier, ranger, relire.
