# Les proto-types : notes inventoriées, faute de frappe, vérification après coup
type def point {{double}x; {double}y}
type debug on
# v18h : un constructeur n'accepte qu'un type connu ; un proto-type est une
# note, une donnée posée par note set
set a [note set pointt {3 4}]
set v [note set vitesse 12.5]
set w [note set vitesse abc]
type debug off
type def vitesse double
puts [type debug report]
