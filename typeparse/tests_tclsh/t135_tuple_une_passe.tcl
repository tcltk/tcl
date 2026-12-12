# Un tuple en une passe (v17x) : chaque bloc rassemblé une fois, les K
# composantes calculées dessus. Mêmes résultats que composante par composante
# (TCL_TYPE_NOTUPLE=1 désactive la passe unique, pour comparer).
proc essai {nom script} {
    if {[catch {uplevel 1 $script} r o]} { set r "ERR $r" }
    puts "$nom : $r"
}
proc compare {nom script} {
    set a [uplevel 1 $script]
    set ::env(TCL_TYPE_NOTUPLE) 1
    set b [uplevel 1 $script]
    unset ::env(TCL_TYPE_NOTUPLE)
    puts "$nom : [expr {$a eq $b ? "identique" : "ECART"}] ([llength $a])"
}
set X {}; set Y {}
for {set i 0} {$i < 600} {incr i} { lappend X [expr {$i * 0.5}]; lappend Y [expr {600 - $i * 0.25}] }
set c 0.6; set s 0.8
essai "tuple typé"     {type map {x y} [list {1.0 2.0 3.0} {4.0 5.0 6.0}] {{double}u; {double}v}{($x + $y, $x * $y)}}
essai "types"          {lmap col [type map {x y} [list {1.0 2.0} {4.0 5.0}] {{double}u; {double}v}{($x + $y, $x * $y)}] {type get $col}}
essai "variables"      {type map {x y} [list {1.0 2.0} {4.0 5.0}] {{double}u; {double}v}{($x, $y)}; list $x $y}
essai "trois"          {type map {x} {1.0 2.0} {y} {3.0 4.0} {{double}a; {double}b; {double}c}{($x+$y, $x-$y, $x*$y)}}
essai "fixes"          {type map {x y} [list {1.0 0.0} {0.0 1.0}] {{double}u; {double}v}{($c*$x - $s*$y, $s*$x + $c*$y)}}
essai "entiers"        {type map {x y} [list {1 2} {3 4}] {{int}u; {int}v}{($x + $y, $x * $y)}}
essai "mêlés"          {type map {x y} [list {1 2.5} {3 4}] {{double}u; {double}v}{($x + $y, $x * $y)}}
essai "non fini"       {type map {x y} [list {1.0 -1.0} {1.0 1.0}] {{double}u; {double}v}{($x, $y / ($x - 1.0))}}
essai "texte"          {type map {x y} [list {1.0 abc} {1.0 1.0}] {{double}u; {double}v}{($x, $y)}}
essai "fixe texte"     {set k abc; type map {x y} [list {1.0 2.0} {1.0 1.0}] {{double}u; {double}v}{($x, $k)}}
essai "longueurs"      {type map {x y} [list {1.0 2.0} {1.0}] {{double}u; {double}v}{($x, $y)}}
essai "une colonne"    {set r [type map {x} {1.5 2.5 3.5} {($x * 2)}]; list $r [type get $r] $x}
compare "rotation 600"  {type map {x y} [list $X $Y] {{double}u; {double}v}{($c*$x - $s*$y, $s*$x + $c*$y)}}
compare "colonne 600"   {type map {x} $X {($x / 3.0 + sin($x))}}
set {list.double}P {*}[concat {*}[lmap a $X b $Y {list $a $b}]]
compare "-in 600" {set Q $P; type map -in Q((0,1)::2) {x y} {($c*$x - $s*$y, $s*$x + $c*$y)}}
essai "-in petit"      {set {list.double}D 1 2 3 4; type map -in D((0,1)::2) {x y} {($x + $y, $x - $y)}}
essai "-in tout ou rien" {set {list.double}D 1 2 -3 4; catch {type map -in D((0,1)::2) {x y} {($x, sqrt($x))}} m; list $m $D}
# -in en cases de doubles : calculé et écrit bloc par bloc dans des cases neuves
type def {-compact}pd list.double
essai "-in cases"        {set {pd}C 1 2 3 4; type map -in C((0,1)::2) {x y} {($y, $x)}; list $C [type get $C]}
essai "-in partagée"     {set {pd}C 1 2 3 4 5 6; set C2 $C; type map -in C2((0,1)::3) {x y} {($x*10, $y*10)}; list $C $C2}
essai "-in recouvrement" {set {pd}C 1 2 3 4; type map -in C((0,1)::1) {x y} {($x + 100, $y + 1000)}}
essai "-in annot int"    {set {pd}C 1 2 3 4; catch {type map -in C((0,1)::2) {x y} {{int}a; {int}b}{($x / 2, $y)}} m; list $m $C}
essai "-in échec"        {set {pd}C 1 2 -3 4; catch {type map -in C((0,1)::2) {x y} {($x, sqrt($x))}} m; list $m $C}
set {pd}G {*}[concat {*}[lmap a $X b $Y {list $a $b}]]
compare "-in cases 600"  {set H $G; type map -in H((0,1)::2) {x y} {($c*$x - $s*$y, $s*$x + $c*$y)}}
compare "-in fenêtre 600" {set H $G; type map -in H((1)::2) {y} {($y * $c)}}
