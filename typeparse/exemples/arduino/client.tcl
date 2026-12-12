# client.tcl --
#
# FR : Piloter un Arduino depuis Tcl, avec un protocole décrit par des types.
#        tclsh client.tcl              -> avec le simulateur (sans carte)
#        tclsh client.tcl /dev/ttyACM0 -> avec une vraie carte (Linux)
#        tclsh client.tcl COM3         -> avec une vraie carte (Windows)
#      La carte doit porter arduino.ino. Montage : LED (et résistance) sur la
#      broche 9, potentiomètre sur A0 ; la LED intégrée est sur la broche 13.
#
# EN : Drive an Arduino from Tcl, with a protocol described by types.
#        tclsh client.tcl              -> with the simulator (no board)
#        tclsh client.tcl /dev/ttyACM0 -> with a real board (Linux)
#        tclsh client.tcl COM3         -> with a real board (Windows)
#      The board must run arduino.ino. Wiring: LED (and resistor) on pin 9,
#      potentiometer on A0; the built-in LED is on pin 13.

set ici [file dirname [file normalize [info script]]]
source [file join $ici protocole.tcl]

if {$argc} {
    set port [lindex $argv 0]
    set p [open $port r+]
    fconfigure $p -mode 115200,n,8,1 -blocking 1
    puts "port $port ouvert ; la carte redémarre / board resets..."
    after 2000                          ;# FR: l'Arduino redémarre à l'ouverture
    ard::lien $p $p
    fconfigure $p -blocking 0; read $p; fconfigure $p -blocking 1
    set simulation 0
} else {
    source [file join $ici simulateur.tcl]
    lassign [chan pipe] versSim depuisClient
    lassign [chan pipe] versClient depuisSim
    sim::brancher $versSim $depuisSim
    ard::lien $depuisClient $versClient sim::servir
    set simulation 1
    puts "simulateur / simulator (aucune carte / no board)"
}

# ---------------------------------------------------------------------------
puts "\n=== 1. Clignoter / Blink (LED 13) ==="
set ard::trace 1
ard::pinMode 13 OUTPUT
set ard::trace 0
foreach n {HIGH LOW HIGH LOW} {
    ard::digitalWrite 13 $n
    after 250
}

# ---------------------------------------------------------------------------
puts "\n=== 2. Potentiomètre A0 -> LED PWM 9 ==="
ard::pinMode 9 OUTPUT
for {set i 0} {$i < 6} {incr i} {
    set v [ard::analogRead 14]                  ;# A0 = 14 sur un Uno
    set r [expr {$v / 4}]                       ;# 0..1023 -> 0..255
    ard::analogWrite 9 $r
    puts [format "  A0 = %4d  ->  PWM 9 = %3d  %s" $v $r [string repeat # [expr {$r / 8}]]]
    after 100
}

# ---------------------------------------------------------------------------
puts "\n=== 3. Refusé avant l'envoi / Refused before sending ==="
foreach essai {
    {ard::analogWrite 9 512}
    {ard::pinMode 300 OUTPUT}
    {ard::analogWrite 9 -1}
} {
    catch $essai m
    puts "  $essai\n      -> $m"
}

puts "\n=== 4. Refusé par la carte / Refused by the board ==="
catch {ard::analogWrite 4 100} m
puts "  ard::analogWrite 4 100   (pas de PWM sur 4 / no PWM on 4)\n      -> $m"
catch {ard::analogRead 13} m
puts "  ard::analogRead 13       (pas une entrée analogique)\n      -> $m"

if {$simulation} {
    puts "\n=== 5. Réponse corrompue / Corrupted reply ==="
    set sim::corrompre 1
    catch {ard::analogRead 14} m
    puts "  -> $m"
    puts "  ensuite / then: A0 = [ard::analogRead 14]"
}
