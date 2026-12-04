# t166 : lmap vectorisé sur une procédure typée en ligne droite (lmap x $L {f $x ...}),
# comparé à la boucle ordinaire (TCL_TYPE_NOVECLOOP=1)
type def {-compact}mat3 list(3).list(3).double
type def mats list.mat3
type def {-compact}vec3 list(3).double
type def vecs list.vec3
type def cplx {{double}re; {double}im}
type def cplxs list.cplx
proc {double}tr {{mat3}m; {double}k} {( ((a,b,c),(d,e,f),(g,h,i)) = $m; ($a + $e + $i)*$k )}
proc {vec3}cross {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v; ($b*$f - $c*$e, $c*$d - $a*$f, $a*$e - $b*$d) )}
proc {double}dot {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v; $a*$d + $b*$e + $c*$f )}
proc {double}inv {{double}x} {( 1.0/$x )}
proc {cplx}cmul {{cplx}z; {cplx}w} {( (a,b) = $z; (c,d) = $w; ($a*$c - $b*$d, $a*$d + $b*$c) )}
proc {double}nrm {{vec3}u} {( sqrt([dot $u $u]) )}
set l {}; for {set j 0} {$j < 50} {incr j} {lappend l [list [list $j.5 0.0 1.0] {0.0 1.0 0.0} {0.0 0.0 1.0}]}
set {mats}M {*}$l
set vl {}; for {set j 0} {$j < 50} {incr j} {lappend vl [list $j.0 [expr {$j*0.5}] 1.5]}
set {vecs}V {*}$vl
set {vec3}W 0.5 -1.0 2.0
set cl {}; for {set j 0} {$j < 40} {incr j} {lappend cl [list $j.25 -1.5]}
set {cplxs}Z {*}$cl
set {cplx}Z0 0.5 2.0
set dl {}; for {set j 0} {$j < 20} {incr j} {lappend dl [expr {$j - 10.0}]}
set k 2.0
proc both {script} {
    set r1 [list [catch {uplevel #0 $script} m] $m]
    set ::env(TCL_TYPE_NOVECLOOP) 1
    set r2 [list [catch {uplevel #0 $script} m] $m]
    unset ::env(TCL_TYPE_NOVECLOOP)
    expr {$r1 eq $r2 ? "= [string range $r1 0 70]" : "≠ $r1 / $r2"}
}
proc t {name script} {puts "$name : [both $script]"}
t "tr"            {proc a {M k} {set r [lmap x $M {tr $x $k}]; list $r $x [type get [lindex $r 0]]}; a $M $k}
t "cross"         {proc a {V W} {lmap v $V {cross $v $W}}; a $V $W}
t "cross inv"     {proc a {V W} {lmap v $V {cross $W $v}}; a $V $W}
t "dot"           {proc a {V} {lmap v $V {dot $v $v}}; a $V}
t "nrm"           {proc a {V} {lmap v $V {nrm $v}}; a $V}
t "cmul"          {proc a {Z Z0} {lmap z $Z {cmul $z $Z0}}; a $Z $Z0}
t "inv 0"         {proc a {dl} {lmap d $dl {inv $d}}; a $dl}
t "littéral"      {proc a {M} {lmap x $M {tr $x 3.5}}; a $M}
t "entier"        {proc a {M} {lmap x $M {tr $x 3}}; a $M}
t "liste nue"     {proc a {l k} {lmap x $l {tr $x $k}}; a $l $k}
t "mauvais type"  {proc a {V k} {lmap x $V {tr $x $k}}; a $V $k}
t "var absente"   {proc a {M} {lmap x $M {tr $x $nope}}; a $M}
t "un mélangé"    {proc a {M k} {set m2 [lreplace $M 7 7 {1 2 3}]; lmap x $m2 {tr $x $k}}; a $M $k}
t "trace var"     {proc a {M k} {set n 0; trace add variable x write {apply {args {upvar n n; incr n}}}; set r [lmap x $M {tr $x $k}]; list $n [llength $r]}; a $M $k}
t "trace lue"     {proc a {M k} {set n 0; trace add variable k read {apply {args {upvar n n; incr n}}}; set r [lmap x $M {tr $x $k}]; list $n [llength $r]}; a $M $k}
t "trace cmd"     {proc a {M k} {set ::nt 0; trace add execution tr enter {apply {args {incr ::nt}}}; set r [lmap x $M {tr $x $k}]; trace remove execution tr enter {apply {args {incr ::nt}}}; list $::nt [llength $r]}; a $M $k}
t "global"        {set k 2.0; set r [lmap x $M {tr $x $k}]; list [llength $r] [lindex $r end]}
t "court"         {proc a {M k} {lmap x [lrange $M 0 2] {tr $x $k}}; a $M $k}
t "redéfinie"     {proc a {M k} {lmap x $M {tr $x $k}}; a $M $k; proc {double}tr {{mat3}m; {double}k} {( ((a,b,c),(d,e,f),(g,h,i)) = $m; $a*$k )}; a $M $k}
