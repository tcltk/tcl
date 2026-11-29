source [file join [file dirname [info script]] .. exemples tutoriel indexeur.tcl]
namespace import idx::get
set L [dict create r0 {c0 1 c1 2 c2 3} r1 {c0 4 c1 5 c2 6} r2 {c0 7 c1 8 c2 9}]
proc montre {ref} {
    if {[catch {uplevel 1 [list ::idx::get $ref]} r]} {set r "ERREUR : $r"}
    puts [format "%-44s -> %s" $ref $r]
}
foreach ref {
    L(r0.c0) L(r0.(c0,c1)) L((r0,r1,r2).c0) L((r0,r1).(c0,c1))
    L(r0.c0,r1.c1,r2.c2) L(r0.(c0,c1),r1.(c1,c2)) L((r0,r1).c0,(r0,r1).c2)
    L((r0,r1).(c0,c1),(r1,r2).(c1,c2)) L(r0,r1,r2)
    {L("c0",("r0",r0.c0,"r1",r1.c0,"r2",r2.c0),"c1",("r0",r0.c1,"r1",r1.c1,"r2",r2.c1))}
} { montre $ref }
set N {{lexeme START} {lexeme DOT} {lexeme COMMA}}
montre N(0:end.lexeme)
montre N(1:2.lexeme)
set rows r1
montre L($rows.c0)
montre L(r0.c0)) 
montre L((r0.c0)
montre L(r0..c0)
puts [idx::script L((r0,r1).(c0,c1))]
puts [idx::script {L("c0",("r0",r0.c0,"r1",r1.c0))}]
puts [idx::script N(0:end.lexeme)]
