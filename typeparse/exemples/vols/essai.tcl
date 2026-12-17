source [file join [file dirname [info script]] vols.tcl]
proc t {l s} { if {[catch {uplevel 1 $s} r]} {set r "ERREUR $r"}; puts [format "%-34s %s" $l $r] }
Network create net
foreach {c v} {CDG Paris LYS Lyon NCE Nice BOD Bordeaux} { net airport $c $v }
net aircraft F-ABCD 180
net aircraft F-EFGH 150
set f1 [net flight AF100 CDG NCE 07:00 08:30 F-ABCD]
set f2 [net flight AF101 NCE CDG 09:15 10:45 F-ABCD]
set f3 [net flight AF102 CDG BOD 12:00 13:10 F-ABCD]
set g1 [net flight AF200 LYS CDG 06:30 07:35 F-EFGH]
set g2 [net flight AF201 CDG LYS 08:40 09:45 F-EFGH]
set g3 [net flight AF202 LYS NCE 10:30 11:30 F-EFGH]
net rotate F-ABCD $f1 $f2 $f3
net rotate F-EFGH $g1 $g2 $g3
t {rotation de F-ABCD}                {join [net rotation F-ABCD] " | "}
t {rotation de F-EFGH}                {join [net rotation F-EFGH] " | "}
t {Lyon → Bordeaux}                   {net itinerary LYS BOD}
t {Lyon → Nice}                       {net itinerary LYS NCE}
set x [net flight AF110 NCE LYS 09:10 10:05 F-ABCD]
t {escale incohérente}                {net insertAfter $f1 $x}
set y [net flight AF120 CDG NCE 09:00 10:20 F-ABCD]
t {mauvais avion}                     {net insertAfter $g1 $y}
set z [net flight AF105 CDG LYS 11:00 11:50 F-ABCD]
t {trop court après AF101}            {net insertAfter $f2 $z}
set w [net flight AF103 BOD CDG 14:00 15:10 F-ABCD]
t {insertion après AF102}             {net insertAfter $f3 $w; join [net rotation F-ABCD] " | "}
t {Bordeaux → Paris}                  {net itinerary BOD CDG}
t {vols dans l'arène}                 {net size}
t {balayage : 3 vols jamais placés}   {net sweep}
t {annuler AF202}                     {net cancel $g3; join [net rotation F-EFGH] " | "}
t {Lyon → Nice, sans AF202}           {net itinerary LYS NCE}
t {balayage : AF202}                  {net sweep}
t {un lien vers un vol balayé}        {catch {set ${g3}(number)}}
set ns [info object namespace net]
net destroy
t {destroy libère tout}               {namespace exists $ns}
