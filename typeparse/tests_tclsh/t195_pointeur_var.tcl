# t195 — le lien var garde la variable résolue (le pointeur, 17 décembre) :
# même résultat que la relecture du nom, dans tous les cas de vie de la cible.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-38s %s" $label $r]
}
catch {type forget P195}
type def P195 { "Fin" | { {int}d; {var.P195}next }cell }
namespace eval ::p195 { set {::P195}FIN Fin }
set {P195}::p195::b [list 2 ::p195::FIN]
set {P195}a [list 1 ::p195::b]
t {lecture}                          {set a(cell.next.cell.d)}
t {relecture (pointeur gardé)}       {set a(cell.next.cell.d)}
set ::p195::b [list 20 ::p195::FIN]
t {la cible a changé}                {set a(cell.next.cell.d)}
proc trace195 {args} { lappend ::vu195 lu }
trace add variable ::p195::b read trace195
t {trace de lecture}                 {set ::vu195 {}; set a(cell.next.cell.d); set ::vu195}
trace remove variable ::p195::b read trace195
unset ::p195::b
t {cible supprimée}                  {set a(cell.next.cell.d)}
set {P195}::p195::b [list 3 ::p195::FIN]
t {cible recréée}                    {set a(cell.next.cell.d)}
namespace delete ::p195
t {espace supprimé}                  {set a(cell.next.cell.d)}
namespace eval ::p195 { set {::P195}FIN Fin }
set {P195}::p195::b [list 4 ::p195::FIN]
t {espace recréé}                    {set a(cell.next.cell.d)}
interp create i195
t {un autre interpréteur}            {i195 eval {set x 1}; set a(cell.next.cell.d)}
interp delete i195
set c $a
unset a
t {une copie garde le pointeur}      {set c(cell.next.cell.d)}
