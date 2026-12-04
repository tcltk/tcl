# t167 : ::tcl::expr::parse, ::tcl::expr::format, ::tcl::expr::literal (les expressions canoniques)
set a 5; set b 7
foreach e {
  {$a > 3 ? $a * $b : -$b}
  {$a + max($b, 3) * 2}
  {srand(3) > 0}
  {{[exit]} eq {a $b "c}}
  {0x10 + 1e3 + {16} + "x y" ne "a"}
  {$a ** 2 ** 3}
  {($a, $b, 1.5)}
  {hypot($a, $b) + abs(-$a) + !0 + ~5}
  {true && $a in {5 6}}
  {"$a$b" eq "57"}
  {[llength {a b c}] * 2}
  {1 + [( $a + 1 )] * 2}
} {
  set t [::tcl::expr::parse $e]
  set f [::tcl::expr::format $t]
  set t2 [::tcl::expr::parse $f]
  set f2 [::tcl::expr::format $t2]
  set v1 [catch {expr $e} r1]; set v2 [catch {expr $f} r2]
  puts "$e\n   arbre  : $t\n   forme  : $f\n   aller-retour : [expr {$t eq $t2 && $f eq $f2 ? "=" : "≠ $t2 / $f2"}]  valeur : [expr {[list $v1 $r1] eq [list $v2 $r2] ? "= $r1" : "≠ $r1 / $r2"}]"
}
puts "== construire avec des valeurs, refuser les arbres faux"
set a 5; set b 7
set v {a b}; set w {[exit]}
# construire une expression avec des valeurs piégées : sans relecture
set t [list [::tcl::expr::literal $v] eq [::tcl::expr::literal {a b}]]
puts "$t -> [::tcl::expr::format $t] -> [expr [::tcl::expr::format $t]]"
set t [list [::tcl::expr::literal $w] eq [::tcl::expr::literal x]]
puts "$t -> [::tcl::expr::format $t] -> [expr [::tcl::expr::format $t]]"
foreach x [list "a\}b" "x\\" "a\nb" {$x [y]} "\\\n" {"q} {}] {
  set l [::tcl::expr::literal $x]
  puts "literal [list $x] -> $l -> [expr [::tcl::expr::format [list $l eq $l]]] / [string equal [expr $l] $x]"
}
foreach bad {
  {{[exit]} + 1} {{exit} + 1} {{${a}} +} {{${a}} bogus 1} {{} max} {{1 ? 2}} {{} - {[exit]}} {{{${a}} ? {1 , 2}}}
  {{{a b}} eq x} {{${a}}junk + 1} {1 + {"[exit]"}}
} {puts "$bad : [catch {::tcl::expr::format $bad} e] $e"}
puts "== une expression qui commence par \[( (défaut de la TIP 759 corrigé : noyau/expr-raccourci-en-tete.patch)"
set a 5
foreach e {{[( $a + 1 )] * 2} {[(1)] + 5} {[( 2 )] ** [( 3 )]} {[( $a )]}} {
    puts "  expr {$e} = [expr $e] ; forme canonique [::tcl::expr::format [::tcl::expr::parse $e]] = [expr [::tcl::expr::format [::tcl::expr::parse $e]]]"
}
puts "  [catch {expr {[(1)] + }} e] [lindex [split $e \n] 0]"
puts "  [list "x[( $a + 1 )]y" [subst {v=[( $a*2 )]}] [string length [( $a + 100 )]]]"
