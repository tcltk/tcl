# bench_matrices.tcl -- matrices annotées mat(n,m) contre listes brutes (timerate)
#   usage : tclsh bench_matrices.tcl

type def {mat({int}n, {int}m)} {list($n).list($m).double}

proc mul {A B} {
    set m [llength [lindex $B 0]]
    set C {}
    foreach row $A {
        set r {}
        for {set j 0} {$j < $m} {incr j} {
            set s 0.0
            foreach a $row b $B {set s [expr {$s + $a * [lindex $b $j]}]}
            lappend r $s
        }
        lappend C $r
    }
    return $C
}
proc det3 {M} {
    lassign $M r0 r1 r2
    lassign $r0 a b c; lassign $r1 d e f; lassign $r2 g h i
    expr {$a*($e*$i-$f*$h) - $b*($d*$i-$f*$g) + $c*($d*$h-$e*$g)}
}
proc rnd {n m} {
    lmap i [lseq $n] {lmap j [lseq $m] {expr {double(($i*7+$j*3)%11)}}}
}
proc id {x} {return $x}

set R3 [rnd 3 3];   set {mat(3,3)}T3 {*}$R3
set R10 [rnd 10 10]; set {mat(10,10)}T10 {*}$R10

puts "construire 3x3, brut   : [timerate {set X [list {1 2 3} {4 5 6} {7 8 9}]}]"
puts "construire 3x3, annoté : [timerate {set {mat(3,3)}X {1 2 3} {4 5 6} {7 8 9}}]"
puts ""
puts "lire, brut (lindex)        : [timerate {lindex $R3 1 2}]"
puts "lire, annoté (lindex)      : [timerate {lindex $T3 1 2}]"
puts "lire, annoté (chemin)      : [timerate {set T3(1.2)}]"
puts ""
puts "écrire, brut (lset)        : [timerate {lset R3 1 2 5.0}]"
puts "écrire, annoté (lset)      : [timerate {lset T3 1 2 5.0}]"
puts "écrire, annoté (chemin)    : [timerate {set T3(1.2) 5.0}]"
puts ""
puts "produit 3x3, brut          : [timerate {set C [mul $R3 $R3]}]"
puts "produit 3x3, annoté        : [timerate {set C3 {mat(3,3)}[mul $T3 $T3]}]"
puts "produit 10x10, brut        : [timerate {set C [mul $R10 $R10]}]"
puts "produit 10x10, annoté      : [timerate {set C10 {mat(10,10)}[mul $T10 $T10]}]"
puts "produit 10x10, sans revérif: [timerate {set C [mul $T10 $T10]}]"
puts ""
puts "déterminant 3x3, brut      : [timerate {det3 $R3}]"
puts "déterminant 3x3, annoté    : [timerate {det3 $T3}]"
puts ""
puts "passer une 10x10, brut     : [timerate {id $R10}]"
puts "passer une 10x10, annoté   : [timerate {id $T10}]"
