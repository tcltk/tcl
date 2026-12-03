# v18m : le type diagnostique ce qu'il affirme (::tcl::unsupported::typeprofile)
# Un type ne change jamais (pas de redéfinition, pas de référence en avant) :
# son profil se calcule une fois, à la fin de type def (forme compacte
# comprise), ou à la première demande pour un type anonyme. Le test le
# confronte à ce que fait le reste du code : décalages des champs (contre
# pathprofile, qui les compte autrement), rangement réel après type cast,
# règle nue des boucles, accumulateurs typés vectorisés ou non, champ
# substitué, et des produits tirés au hasard.
type def point {{double}x; {double}y}
type def poly list.point {-compact}polyc
type def obj {{double}x; {double}y; {int(s,32)}k}
type def objs list.obj {-compact}objc
type def mm double
type def pos double(($>0))
set ::max 10
type def borne {double(($<$::max))}
type def pair int(($%2==0))
type def court {double(([string length $]<5))}
type def arbre {{double}v; {list.arbre}fils}
type def {-compact}pixel {{int(u,8)}r; {int(u,8)}g; {int(u,8)}b}
type def vec3 list(3).double
type def nombre {{int}i | {double}d}

proc montre {t} {
    if {[catch {::tcl::unsupported::typeprofile $t} d]} {puts "$t : ERREUR $d"; return}
    puts "$t :"
    dict for {k v} $d {puts "    $k $v"}
}
puts "== profils"
foreach t {int double string mm pos borne pair court point poly polyc obj
        objc arbre list.arbre pixel list.pixel vec3 list.vec3 list.double
        list.int nombre list.nombre dict.double {list(1:4).int} list(2).point} {
    montre $t
}
puts "== erreurs"
puts [catch {::tcl::unsupported::typeprofile inconnu} m]:$m
puts [catch {::tcl::unsupported::typeprofile} m]:$m

set bad 0
proc ecart {m} {global bad; incr bad; puts "  ÉCART $m"}

puts "== champs : profil du type contre profil de chemin"
proc champs {T L} {
    set d [::tcl::unsupported::typeprofile $T]
    if {![dict exists $d fields]} return
    set n 0
    foreach f [dict get $d fields] {
        lassign $f nom ft cel
        if {$cel eq "no cells"} continue
        set off [dict get $cel offset]
        set p [lindex [dict get [::tcl::unsupported::pathprofile *.$nom $L] paths] 0]
        set r [dict get $p read]
        if {[dict get $cel leaves] == 1} {
            if {![regexp {offset (\d+)} $r -> o] || $o != $off} {
                ecart "$T.$nom : type offset $off, chemin $r"
            }
        }
        if {[dict get $p type] ne $ft} {ecart "$T.$nom : type $ft, chemin [dict get $p type]"}
        incr n
    }
    return $n
}
puts "  point/polyc [champs point polyc], obj/objc [champs obj objc], pixel [champs pixel list.pixel]"

puts "== rangement réel après type cast"
proc range {T v} {
    set d [::tcl::unsupported::typeprofile $T]
    set st [::tcl::unsupported::storage [type cast $T $v]]
    set annonce [dict get $d storage]
    set ok [expr {($annonce eq "cells") == ($st eq "cells")}]
    if {!$ok} {ecart "$T : profil $annonce, réel $st"}
    puts "  $T : profil {$annonce}, réel $st"
}
set pts {{1 2} {3 4} {5 6}}
range poly $pts
range polyc $pts
range list.pixel {{1 2 3} {4 5 6}}
range list.double {1.0 2.0 3.0}
range objc {{1 2 3} {4 5 6}}
range list.vec3 {{1 2 3} {4 5 6}}

puts "== règle des boucles : elemLoop contre foreach"
proc boucle {T v} {
    set d [::tcl::unsupported::typeprofile $T]
    set l [type cast $T $v]
    foreach x $l {set g [type get $x]; break}
    set reel [expr {$g eq "" ? "bare" : "typed"}]
    if {$reel ne [dict get $d elemLoop]} {ecart "$T : profil [dict get $d elemLoop], foreach $reel ($g)"}
    puts "  $T : [dict get $d elemLoop] / $reel"
}
boucle list.double {1.0 2.0}
boucle list.int {1 2}
boucle list.mm {1.0 2.0}
boucle poly $pts
boucle list.nombre {1 2.5}
boucle list.vec3 {{1 2 3}}
boucle list.pos {1.0 2.0}

puts "== nombre simple : accumulateur typé vectorisé ou non"
proc accu {T} {
    set d [::tcl::unsupported::typeprofile $T]
    set L [lmap k [lseq 1 64] {expr {$k*2}}]
    proc f {L} "set {$T}s 2; foreach x \$L {set s \[expr {\$s + \$x}\]}; set s"
    ::tcl::unsupported::mapreport clear; ::tcl::unsupported::mapreport on
    catch {f $L}
    set st [::tcl::unsupported::mapreport get]; ::tcl::unsupported::mapreport off
    set vec [expr {[string match {*vectorized simple*} $st] || [string match {*vectorized complex*} $st]}]
    set simple [expr {[dict exists $d numeric] && [dict get $d numeric] eq "simple"}]
    if {$vec != $simple} {ecart "$T : numeric [dict get $d numeric], vectorisé $vec"}
    puts "  $T : numeric [dict get $d numeric], vectorisé $vec"
}
foreach T {double int mm pos borne pair} {accu $T}

puts "== champ substitué : fieldsScalar contre pathprofile *.\$f"
foreach {T L} {point polyc obj objc pixel list.pixel} {
    set d [::tcl::unsupported::typeprofile $T]
    set r [dict get [lindex [dict get [::tcl::unsupported::pathprofile {*.$f} $L] paths] 0] read]
    set dyn [string match {*offset at run time*} $r]
    if {$dyn != [dict get $d fieldsScalar]} {ecart "$T : fieldsScalar [dict get $d fieldsScalar], chemin $r"}
    puts "  $T : fieldsScalar [dict get $d fieldsScalar], fieldsSame [dict get $d fieldsSame] / $r"
}

puts "== récursif : pas de cases"
foreach T {arbre list.arbre point} {
    set d [::tcl::unsupported::typeprofile $T]
    if {[dict get $d recursive] && [dict get $d cells] ne "none"} {ecart "$T récursif avec cases"}
    puts "  $T : recursive [dict get $d recursive], cells [dict get $d cells]"
}

puts "== produits tirés au hasard"
expr {srand(153)}
set feuilles {double double(32) int(s,32) int(u,8) int(s,16) int(u,64) list(2).double}
set nb 0
for {set q 0} {$q < 150} {incr q} {
    set n [expr {1 + int(rand()*5)}]
    set def {}
    for {set j 0} {$j < $n} {incr j} {
        lappend def "{[lindex $feuilles [expr {int(rand()*[llength $feuilles])}]]}f$j"
    }
    type def P$q [join $def {; }]
    type def LP$q list.P$q {-compact}LC$q
    incr nb [champs P$q LC$q]
    # la taille d'une case : stride annoncé contre le pas du chemin
    set d [::tcl::unsupported::typeprofile P$q]
    regexp {stride (\d+)} [dict get $d cells] -> s1
    regexp {stride (\d+)} [dict get [lindex [dict get [::tcl::unsupported::pathprofile *.f0 LC$q] paths] 0] read] -> s2
    if {$s1 != $s2} {ecart "P$q : stride $s1 / $s2"}
    # une valeur : rangée en cases comme annoncé
    set v [lrepeat 3 [lmap x $def {expr {[string match *list* $x] ? {1.0 2.0} : 1}}]]
    if {[::tcl::unsupported::storage [type cast LC$q $v]] ne "cells"} {ecart "LC$q pas en cases"}
}
puts "  150 produits, $nb champs comparés"
puts "écarts : $bad"
