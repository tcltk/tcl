# Formules des livres, en ligne droite

`tclsh formules.tcl` : chaque formule est écrite deux fois, avec les mêmes opérations dans le
même ordre — une procédure typée dont le corps est un tuple (paramètres recueillis par
affectation par tuples), et la même chose en Tcl ordinaire (`lassign`, `expr`, `list`).
Les résultats doivent être égaux au bit près (`=`), puis on compare les temps : Tcl ordinaire,
procédure typée sans ligne droite (`TCL_TYPE_NOSTRAIGHT=1`), procédure typée en ligne droite.

Mesuré le 4 décembre 2026 (v18m, Linux, -O2) :

| formule                            | ordinaire | typé    | ligne droite | gain |
|------------------------------------|----------:|--------:|-------------:|-----:|
| complexes : produit                | 0,80 µs   | 1,70 µs | 1,32 µs      | ×0,6 |
| complexes : quotient               | 1,12 µs   | 1,98 µs | 1,35 µs      | ×0,8 |
| quaternions : produit de Hamilton  | 1,72 µs   | 3,16 µs | 1,22 µs      | ×1,4 |
| quaternion → matrice de rotation   | 2,22 µs   | 3,73 µs | 0,99 µs      | ×2,2 |
| matrice 3×3 : inverse (comatrice)  | 2,83 µs   | 8,65 µs | 1,75 µs      | ×1,6 |
| solide : déformation de Green      | 3,05 µs   | 5,17 µs | 1,23 µs      | ×2,5 |
| solide : loi de Hooke              | 2,13 µs   | 5,18 µs | 1,68 µs      | ×1,3 |
| solide : invariants, von Mises     | 2,50 µs   | 4,41 µs | 1,12 µs      | ×2,2 |
| 1 000 points F → E → S → von Mises | 7,95 ms   | 17,4 ms | 6,19 ms      | ×1,3 |

Les petites formules (complexes) restent plus lentes que le Tcl ordinaire : la vérification
des arguments typés (~0,36 µs pour deux `{cplx}`) et le retour d'un produit dominent six
multiplications. Voir REPRISE, « Optimisations futures ».
