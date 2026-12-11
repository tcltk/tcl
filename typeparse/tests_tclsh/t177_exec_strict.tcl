# t177 — exec en lecture stricte (TIP 1 § 4) : un mot à tête suffit, et les
# têtes sont la seule syntaxe de la commande ; tout autre mot est un argument
# littéral, même « > », « | » ou un « & » final. Programmes : tclsh lui-même,
# pour que le test tourne partout.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-40s %s" $label [string map [list \n |] $r]]
}
close [file tempfile tmp]               ;# fermé avant d'être effacé (Windows)
set dir [file join [file dirname $tmp] t177_[pid]]
file delete $tmp
file mkdir $dir
proc script {nom corps} {
    set f [open [file join $::dir $nom.tcl] w]; puts $f $corps; close $f
    return [file join $::dir $nom.tcl]
}
set sh [info nameofexecutable]
set echo [script echo {puts [join $argv]}]
set echo2 [script echo2 {puts [join $argv]; puts stderr [lindex $argv end]}]
set cat [script cat {fconfigure stdout -translation lf; puts -nonewline [read stdin]}]
set tri [script tri {puts [join [lsort [split [string trim [read stdin]] \n]] \n]}]
set compte [script compte {set n 0; while {[gets stdin l] >= 0} {incr n}; puts $n}]
set f [file join $dir sortie.txt]

puts "-- les étapes"
t {classique, inchangé}                 {exec $sh $echo a b | $sh $cat}
t {deux étapes}                         {exec $sh $echo b a {|}$sh $cat}
t {{|} sur le premier programme}        {exec {|}$sh $echo x {|}$sh $cat}
t {trois étapes}                        {exec $sh $echo c {|}$sh $cat {|}$sh $compte}

puts "-- les mots restent des données"
t {> < 2>@1 | & littéraux}              {exec $sh $echo > < 2>@1 | & {|}$sh $cat}
t {valeur substituée}                   {set v >; exec $sh $echo $v {|}$sh $cat}
t {{--} : pas une option}               {catch {exec {--}-keepnewline} m; lindex [split $m :] 0}

puts "-- les redirections"
t {{>} puis {<}}                        {exec $sh $echo x {>}$f; exec {|}$sh $cat {<}$f}
t {{>>}}                                {exec $sh $echo y {>>}$f; exec {|}$sh $cat {<}$f}
t {fichier nommé @x}                    {exec $sh $echo z {>}[file join $dir @x]; exec {|}$sh $cat {<}[file join $dir @x]}
t {{<<} texte}                          {exec {|}$sh $cat {<<}"un > deux"}
t {stderr : erreur par défaut}          {exec $sh $echo2 out err}
t {{2>@}result}                         {exec $sh $echo2 out err {2>@}result}
t {{2>@}null}                           {exec $sh $echo2 out err {2>@}null}
t {{2>} fichier}                        {exec $sh $echo2 out err {2>}$f; exec {|}$sh $cat {<}$f}
t {{>&} fichier}                        {exec $sh $echo2 out err {>&}$f; exec {|}$sh $tri {<}$f}
t {{|&} étape suivante}                 {exec $sh $echo2 out err {|&}$sh $tri}
t {{<@}null}                            {exec {|}$sh $compte {<@}null}
t {{>@}null}                            {exec $sh $echo perdu {>@}null}
t {-keepnewline mêlé}                   {string length [exec -keepnewline $sh $echo a {|}$sh $cat]}

puts "-- l'arrière-plan : l'adverbe {&}exec"
proc attend {f} {
    for {set i 0} {$i < 200 && (![file exists $f] || [file size $f] == 0)} {incr i} {
	after 20
    }
    after 50
    set c [open $f]; set r [string trim [read $c]]; close $c
    return $r
}
set g [file join $dir fond.txt]
t {un pid par étape}                    {llength [{&}exec $sh $echo a & {|}$sh $cat {>}$g]}
t {  sortie (& littéral)}               {attend $g}
catch {file delete $g}
t {syntaxe classique}                   {llength [{&}exec $sh $echo ancien > $g]}
t {  sortie}                            {attend $g}
t {{2>@}result refusé}                  {{&}exec $sh $echo a {2>@}result}
t {adverbe inconnu}                     {{%}exec $sh $echo a}

puts "-- les erreurs, sans effet de bord"
t {sortie deux fois}                    {list [catch {exec $sh $echo {>}$f.1 {>}$f.2} m] $m [file exists $f.1]}
t {{|&} en premier}                     {exec {|&}$sh $cat}
t {sans programme}                      {exec {<<}x}
t {tête inconnue}                       {exec $sh $echo {%}x}
t {{<@}result}                          {exec $sh $cat {<@}result}
t {canal inconnu}                       {exec $sh $echo x {>@}canal99}

after 200
catch {file delete -force $dir}
