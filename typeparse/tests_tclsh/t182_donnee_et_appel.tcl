# t182 — une liste a deux usages : une donnée (un tableau de valeurs) et un
# appel (le tableau de mots que reçoit une commande). list et lappend sans
# type restent ambivalents. Une valeur rangée, ou un élément d'une liste
# typée, est une donnée : une préposition y est une erreur, les notes {(…)}
# passent. Un appel se construit par call : une valeur de type command/l qui
# garde ses têtes, dont la rection est vérifiée dès la construction quand le
# verbe existe (13 décembre).
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} {set r "ERREUR $r"}
    puts [format "%-36s %s" $label $r]
}

puts "-- une donnée"
t {set x {~}5}                       {set x {~}5}
t {set {int}x {-v}5}                 {set {int}x {-v}5}
t {set {list}L {~}5 7}               {set {list}L {~}5 7}
set {list.int}N 1
t {lappend N {~}5}                   {lappend N {~}5}
t {lappend N {zz}5}                  {lappend N {zz}5}
t {lappend N {(zz)}5 : une note}     {lappend N {(zz)}5; note get [lindex $N end]}
t {lset N 0 {~}9}                    {lset N 0 {~}9}
t {linsert $N 0 {~}9}                {linsert $N 0 {~}9}
t {lreplace $N 0 0 {~}9}             {lreplace $N 0 0 {~}9}
t {set x {(zz)}5 : une note}         {set x {(zz)}5; note get $x}
type def temp {{double}celsius, {double}fahrenheit}
t {lappend : étiquette}              {set {list.temp}T {/celsius}1.0; lappend T {/fahrenheit}2.0; lmap x $T {type get $x}}

puts "-- list et lappend sans type : ambivalents"
t {list : un appel}                  {eval [list lsearch {a b} {~}^b]}
t {lappend : un appel}               {set C [list lsearch {a b}]; lappend C {~}^b; eval $C}
t {list : l'erreur à l'évaluation}   {set C [list concat {zz}5]; eval $C}

puts "-- call : un appel"
t {call}                             {set c [call lsearch {a b} {~}^b]; list [type get $c] [eval $c]}
t {sa chaîne garde les têtes}        {call lsearch {a b} {~}^b}
t {la rection à la construction}     {call concat {zz}5}
t {une tête que le verbe ne régit pas} {call lsearch {a b} {zz}^b}
t {verbe pas encore défini}          {set c [call plustard {~}x]; type get $c}
proc plustard {x} {annot x}
annot admit plustard {~}
t {défini ensuite : à l'évaluation}  {eval $c}
t {uplevel}                          {uplevel #0 [call lsearch {a b} {~}^a]}
t {after}                            {after 0 [call set ::fini {(n)}1]; update; set ::fini}
t {un adverbe ("&" : {&} est le lien)} {call "&"exec true}
t {dans un script}                   {set {script}s [call set y 1] [call lsearch {a b} {~}^b]; eval $s}
t {sans argument}                    {call}
t {command /s, /e}                   {set a 4; set {command}e {/e}{$a * 2}; set {command}s {/s}{lsearch {a b} b}; list [eval $e] [eval $s]}

puts "-- compléter un appel (linsert, lappend, lreplace, lset)"
t {linsert sur une liste}            {set cb [list lsearch {a b}]; eval [linsert $cb end {~}^b]}
t {linsert sur un call}              {set cb [call lsearch {a b}]; eval [linsert $cb end {~}^b]}
t {expansion}                        {set cb [call lsearch {a b}]; {*}[linsert $cb end {~}^a]}
t {lappend sur un call}              {set cb [call lsearch {a b}]; lappend cb {~}^b; eval $cb}
t {lappend : la rection du verbe}    {set cb [call lsearch {a b}]; lappend cb {zz}^b}
t {lreplace sur un call}             {set cb [call lsearch {a b} x]; eval [lreplace $cb end end {~}^b]}
t {lset sur un call}                 {set cb [call lsearch {a b} x]; lset cb end {~}^b; eval $cb}
t {lset : la rection du verbe}       {set cb [call lsearch {a b} x]; lset cb end {zz}^b}

puts "-- la tête de type sur l'argument liste"
t {lappend sous contrat command}     {set {command}cv {/l}[list lsearch {a b}]; lappend cv {~}^b; list [type get $cv] [eval $cv]}
t {lappend sous contrat : la rection} {set {command}cv {/l}[list lsearch {a b}]; lappend cv {zz}^b}
t {lappend sous contrat : /s en mots}      {set {command}cs {/s}{lsearch {a b} b}; lappend cs {~}x}
t {linsert en fin : la rection}      {linsert [call lsearch {a b}] end {zz}^b}
t {linsert {command} : liste}        {set L [list lsearch {a b}]; set r [linsert {command}$L end {~}^b]; list [type get $r] [eval $r]}
t {linsert {command} : un call}      {set r [linsert {command}[call lsearch {a b}] end {~}^a]; list [type get $r] [eval $r]}
t {linsert {command/l}}              {type get [linsert {command/l}[list lsearch {a b}] end b]}
t {lreplace {command}}               {set r [lreplace {command}[list lsearch {a b} x] end end b]; list [type get $r] [eval $r]}
t {{command} : la rection}           {linsert {command}[list lsearch {a b}] end {zz}^b}
t {{command} sur /s : ses mots}               {set {command}s {/s}{lsearch {a b} b}; linsert {command}$s end x}
t {{command/s} écrit : des mots}              {linsert {command/s}[list lsearch {a b}] end x}
t {lappend {command} : pose le contrat} {unset -nocomplain k; lappend {command}k lsearch {a b} b; list [type get $k] [eval $k]}
t {lappend {command} : même contrat} {lappend {command}k x; type get $k}
t {lappend : un autre contrat}       {lappend {list.int}k 1}
t {linsert {list.int}}               {set r [linsert {list.int}{1 2} end 3]; type get $r}
t {linsert {list.int} : refus}       {linsert {list.int}{1 2} end x}
t {lappend {list.int} : pose}        {set p {1 2}; lappend {list.int}p 3; list $p [type get $p] [catch {lappend p x} m] $m}
t {lset {list.int}}                  {set q {1 2}; lset {list.int}q 0 7; list $q [type get $q]}
t {dans une procédure}               {proc f {} {lappend {list.int}n 1 2; lset {list.int}n 0 7; list $n [type get $n] [eval [linsert {command}[call lsearch {a b}] end b]]}; f}
