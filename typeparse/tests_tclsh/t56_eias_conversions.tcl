# t56 : EIAS : une valeur typée dont la chaîne est un nombre se lit comme un nombre
#   (string, énumération, produit d'un seul champ) ; string is juge la chaîne.
type def pi {"3.14159"}
set {pi}PI 3.14159
puts "expr * : [expr {$PI * 2}]   double: [expr {double($PI)}]   string is double: [string is double $PI]"
type def k {"7", "8"}; set {k}K 7; puts "enum 7 + 1 : [expr {$K + 1}]  incr: [catch {incr K} m] $m"
set {string}S 12; puts "string 12 + 1 : [expr {$S + 1}]"
set {string}T abc; puts "string abc : [catch {expr {$T + 1}} m] $m"
type def n {{int}i}; set {n}N 5; puts "produit 1 champ : [expr {$N * 2}]  [string is integer $N]  llength [llength $N]"
type def m {{string}s}; set {m}M 6; puts "produit 1 champ string : [expr {$M + 1}]"
type def w {{n}inner}; set {w}W 9; puts "produit imbriqué : [expr {$W + 1}]"
type def point {{double}x; {double}y}; set {point}P 3 4
puts "produit 2 champs : [catch {expr {$P + 1}} m] $m"
puts "string is list \$P : [string is list $P] ; string is double : [string is double $P]"
proc f {x} { string is double $x }; puts "string is compilé : [f $PI] [f $P]"
proc g {x} { string is integer -strict $x }; puts "compilé int : [g $N]"
set fi {}; puts "failindex : [string is integer -failindex fi $P] $fi"
puts "type gardé : [type get $PI] $PI"
type def k8 {"7", "8"}; set {k8}K8 8; puts "incr hors variantes : [catch {incr K8} m] $m"
