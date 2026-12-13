/*
 * tclTypeParse.c --
 *
 *	Analyseur et "compilateur" des expressions de types, bâtis sur le modèle
 *	de generic/tclCompExpr.c (ParseExpr, ParseLexeme, TclCompileExpr,
 *	CompileExprTree). Correspondance :
 *
 *	  tclCompExpr.c            ici
 *	  ParseExpr                ParseType
 *	  ParseLexeme              ParseTypeLexeme
 *	  TclCompileExpr           TclCompileType
 *	  CompileExprTree          TclCompileTypeTree
 *	  CompileEnv               TypeEnv
 *	  table instruction[]      table builder[]
 *
 *	GRAMMAIRE. Un type s'écrit avec des opérateurs :
 *
 *	  .   imbrication (binaire, associatif à droite, le plus fort)
 *	        list.dict   liste de dictionnaires
 *	        list.list.int
 *	  =   valeur par défaut d'un champ (binaire)
 *	        {num}real = 0
 *	  ;   produit (binaire)          {double}x; {double}y
 *	  ,   somme (binaire)            {int}i, {double}d
 *	  |   union (binaire, v16w)      {int}n | {list(2).int}paire
 *	  {   }nom   groupement, avec un nom optionnel COLLÉ à l'accolade
 *	        fermante. {double}x : champ x de type double. {list.int} :
 *	        simple groupement.
 *	  (   )      arité d'une collection, COLLÉE à list ou dict :
 *	        list          liste extensible
 *	        list(2)       exactement 2 éléments
 *	        dict          toutes les clés sont valides
 *	        dict(x, y)    seules x et y, toutes deux obligatoires
 *	        dict(x, z?)   z peut manquer
 *	        dict(x, z?=0) z peut manquer ; on lui donne alors la valeur 0
 *	        dict()        seule la clé vide
 *	      Les clés sont toujours du texte ; seules les valeurs sont typées
 *	      (dict(x, y).int). list() sans taille est une erreur ; la taille est
 *	      un nombre exact, pas un intervalle.
 *
 *	TROIS SORTES D'OPÉRANDES, chacune avec sa liste (comme litList et
 *	funcList dans ParseExpr) :
 *
 *	  type    mot nu, à gauche d'une "}" ou en position d'opérande
 *	          -> typeList, code OT_TYPE
 *	  nom     mot collé à droite d'une "}"
 *	          -> nameList, code OT_NAME (OT_EMPTY s'il n'y en a pas)
 *	  valeur  "entre guillemets", {entre accolades} ou mot nu après "="
 *	          -> valueList, code OT_VALUE
 *
 *	CLASSIFICATION DES OPÉRATEURS (comme LEAF / UNARY / BINARY) :
 *
 *	  LEAF    TYPEWORD, VALUEWORD, QUOTED, BRACED
 *	  UNARY   OPEN_BRACE "{"  (comme OPEN_PAREN), START
 *	  BINARY  NEST ".", ASSIGN "=", PRODUCT ";", SUM ",",
 *	          CLOSE_BRACE "}" (comme CLOSE_PAREN), END
 *
 *	Écarts volontaires avec tclCompExpr.c :
 *	  - "}" crée un noeud (le groupe nommé), alors que ")" n'en crée pas :
 *	    le nom est son opérande droit.
 *	  - "," et "|" (v16w) lient un peu plus fort que ";" (table prec[]),
 *	    mais ";", "," et "|" ne peuvent pas se mélanger à un même niveau
 *	    sans accolades (règle de la spécification, §4) ; l'analyseur le
 *	    vérifie quand il relie un opérande gauche. La grammaire complète,
 *	    en EBNF : ANNOTATIONS, § 5.2.
 *	  - le champ OpNode.constant n'existe pas : il n'y a pas d'évaluation
 *	    de sous-arbres constants à la compilation d'un type.
 *	  - les tables sont écrites avec des initialiseurs désignés (C99).
 *
 *	Une valeur entre guillemets ou accolades passe par
 *	Tcl_ParseQuotedString / Tcl_ParseBraces, comme les mots de ParseExpr,
 *	puis TclWordKnownAtCompileTime : toute substitution est refusée, car un
 *	type est déclaratif.
 *
 *	Cet ensemble n'est pas compilé contre le vrai Tcl 9.0 ; les noms
 *	TclParseAllWhiteSpace, TclParseInit, TclGrowParseTokenArray,
 *	TclWordKnownAtCompileTime sont ceux de tclCompExpr.c (9.x).
 */

#include "tclTypesInt.h"
#include "tclCompile.h"

#ifndef UCHAR
#define UCHAR(c)	((unsigned char) (c))
#endif

/* --------------------------------------------------------------------
 * L'arbre : OpNode, OperandTypes, Marks
 * -------------------------------------------------------------------- */

typedef struct OpNode {
    int left;			/* "Pointeur" vers l'opérande gauche. */
    int right;			/* "Pointeur" vers l'opérande droit. */
    union {
	int parent;		/* "Pointeur" vers le parent. */
	int prev;		/* Chaîne des arbres incomplets (en cours). */
    };
    unsigned char lexeme;	/* Code de l'opérateur. */
    unsigned char precedence;	/* Précédence de l'opérateur. */
    unsigned char mark;		/* Marque de parcours. */
} OpNode;

/*
 * Un opérande qui n'est pas un sous-arbre est un code négatif. L'arbre ne
 * dit pas QUELLE feuille : les parcours visitent les feuilles dans l'ordre
 * du texte, et chaque sorte de feuille a sa liste.
 */

enum OperandTypes {
    OT_VARIABLE = -7,		/* opérande : $nom, dans valueList (texte source) */
    OT_SCRIPT = -6,		/* opérande : [script], dans valueList (le texte
				 * entre crochets) */
    OT_TYPEARGS = -5,		/* opérande : type avec arité, mot(args) ;
				 * dans typeList ET argList */
    OT_VALUE = -4,		/* opérande : valeur, dans valueList */
    OT_NAME = -3,		/* opérande : nom, dans nameList */
    OT_TYPE = -2,		/* opérande : type, dans typeList */
    OT_EMPTY = -1		/* "opérande" absent : groupe sans nom */
};

#define IsValueCode(l)	((l) == OT_VALUE || (l) == OT_SCRIPT \
			    || (l) == OT_VARIABLE)
#define IsOperator(l)	((l) >= 0)
#define NotOperator(l)	((l) < 0)

enum Marks {
    MARK_LEFT,			/* Prochain pas : visiter le sous-arbre gauche */
    MARK_RIGHT,			/* Prochain pas : visiter le sous-arbre droit */
    MARK_PARENT			/* Prochain pas : remonter au parent */
};

/* --------------------------------------------------------------------
 * Les lexèmes
 * -------------------------------------------------------------------- */

enum LexemeTypes {
    NODE_TYPE = 0xC0,		/* les deux bits de poids fort */
    BINARY = 0x40,		/* opérateur binaire : un OpNode, 2 opérandes */
    UNARY = 0x80,		/* opérateur unaire : un OpNode, 1 opérande */
    LEAF = 0xC0			/* feuille : pas d'OpNode */
};

enum LexemeCodes {
    /* Lexèmes non catégorisés */

    BAREWORD = 3,		/* Ambigu : TYPEWORD (le contexte tranche). */
    INVALID = 5,		/* Erreur : ponctuation non supportée. */
    COMMENT = 6,		/* "#" jusqu'à la fin de la ligne. */
    UNCLOSED = 7,		/* Erreur : "(" sans ")". */

    /* Lexèmes feuilles */

    TYPEWORD = LEAF | 1,	/* un nom de type : int, pixel, list */
    VALUEWORD = LEAF | 2,	/* mot nu après "=" : 0, -1.5, red */
    QUOTED = LEAF | 3,		/* "valeur" (littéral d'énumération ou défaut) */
    BRACED = LEAF | 4,		/* {valeur} après "=" seulement */
    SCRIPT = LEAF | 5,		/* [script] après "=" : défaut calculé */
    VARIABLE = LEAF | 6,	/* $nom après "=" : paramètre ou variable */

    /* Lexèmes unaires */

    START = UNARY | 4,		/* Racine de l'arbre, fabriquée par ParseType. */
    OPEN_BRACE = UNARY | 5,	/* "{" : l'analogue de OPEN_PAREN. */

    /* Lexèmes binaires */

    SUM = BINARY | 3,		/* "," */
    PRODUCT = BINARY | 4,	/* ";" */
    NEST = BINARY | 5,		/* "." : associatif à droite, comme EXPON. */
    ASSIGN = BINARY | 6,	/* "=" */
    CLOSE_BRACE = BINARY | 7,	/* "}" : comme CLOSE_PAREN, sauf qu'il crée
				 * un noeud (le groupe nommé). */
    END = BINARY | 8,		/* Fin du texte : s'apparie avec START. */
    UNION = BINARY | 9		/* "|" : une union (v16w), au rang de "," */
};

/*
 * Précédences, de la plus faible à la plus forte. "," lie plus fort que
 * ";" : {int}a; {double}d, {int}i est un produit de deux champs, dont le
 * second (sans nom) est la somme {double}d, {int}i.
 */

enum Precedence {
    PREC_END = 1,		/* END */
    PREC_START,			/* START */
    PREC_CLOSE_BRACE,		/* "}" */
    PREC_OPEN_BRACE,		/* "{" */
    PREC_PRODUCT,		/* ";" */
    PREC_SUM,			/* "," */
    PREC_ASSIGN,		/* "=" */
    PREC_NEST			/* "." */
};

/* Précédence d'un lexème : consultation directe. */

static const unsigned char prec[] = {
    [SUM] = PREC_SUM,
    [UNION] = PREC_SUM,
    [PRODUCT] = PREC_PRODUCT,
    [NEST] = PREC_NEST,
    [ASSIGN] = PREC_ASSIGN,
    [CLOSE_BRACE] = PREC_CLOSE_BRACE,
    [END] = PREC_END,
    [START] = PREC_START,
    [OPEN_BRACE] = PREC_OPEN_BRACE
};

/*
 * L'analogue de la table instruction[] : au lieu d'un opcode, l'opération
 * de construction exécutée en remontant dans l'arbre (post-ordre).
 */

enum TypeOps {
    TB_NONE = 0,		/* START, OPEN_BRACE : rien à faire */
    TB_GROUP,			/* "}" : groupement / champ nommé */
    TB_SUM,			/* "," */
    TB_UNION,			/* "|" */
    TB_PRODUCT,			/* ";" */
    TB_NEST,			/* "." */
    TB_ASSIGN			/* "=" */
};

static const unsigned char builder[] = {
    [SUM] = TB_SUM,
    [UNION] = TB_UNION,
    [PRODUCT] = TB_PRODUCT,
    [NEST] = TB_NEST,
    [ASSIGN] = TB_ASSIGN,
    [CLOSE_BRACE] = TB_GROUP,
    [END] = TB_NONE,
    [START] = TB_NONE,
    [OPEN_BRACE] = TB_NONE
};

/* Table octet -> lexème, pour ParseTypeLexeme (0 : à analyser plus loin). */

static const unsigned char Lexeme[] = {
    ['"'] = QUOTED,
    ['{'] = OPEN_BRACE,
    ['}'] = CLOSE_BRACE,
    [','] = SUM,
    ['|'] = UNION,
    [';'] = PRODUCT,
    ['.'] = NEST,
    ['='] = ASSIGN,
    ['!'] = INVALID, ['$'] = INVALID, ['%'] = INVALID, ['&'] = INVALID,
    ['\''] = INVALID, ['('] = INVALID, [')'] = INVALID, ['*'] = INVALID,
    ['+'] = INVALID, ['-'] = INVALID, ['/'] = INVALID, [':'] = INVALID,
    ['<'] = INVALID, ['>'] = INVALID, ['?'] = INVALID, ['@'] = INVALID,
    ['['] = INVALID, ['\\'] = INVALID, [']'] = INVALID, ['^'] = INVALID,
    ['`'] = INVALID, ['~'] = INVALID, [127] = INVALID
};

/* --------------------------------------------------------------------
 * Caractères
 * -------------------------------------------------------------------- */

/* Un nom de type ou de champ : lettres, chiffres, "_" et UTF-8. */

int
TclTypeIsNameChar(int c)
{
    c = UCHAR(c);
    return isalnum(c) || c == '_' || (c & 0x80);
}

/* Un mot nu de valeur (après "=") : tout sauf blanc et ponctuation. */

/* v18b : la suite de membres collée à un nom de type, /v/w (les variantes
 * d'une somme, ou le champ d'un produit) : sa longueur, 0 s'il n'y en a pas */
static Tcl_Size
MemberSpan(const char *p, const char *limit)
{
    const char *q = p;

    while (q + 1 < limit && *q == '/'
	    && (TclTypeIsNameChar(q[1]) || q[1] == '"')) {
	q++;
	if (*q == '"') {
	    /* /"+" : un littéral entre guillemets */
	    for (q++; q < limit && *q != '"'; q++) {
		if (*q == '\\' && q + 1 < limit) {
		    q++;
		}
	    }
	    if (q >= limit) {
		return 0;
	    }
	    q++;
	    continue;
	}
	while (q < limit && TclTypeIsNameChar(*q)) {
	    q++;
	}
    }
    return q - p;
}

static int
IsValueChar(int c)
{
    c = UCHAR(c);
    return !isspace(c) && c != ';' && c != ',' && c != '{' && c != '}'
	    && c != '"' && c != '=';
}

/*
 * Trouve la ")" qui ferme une "(" déjà lue. On saute les chaînes "..." et
 * les accolades {...}, pour qu'une valeur par défaut puisse contenir ")" ou
 * ",". Rend NULL si elle manque.
 */

const char *
TclTypeFindArgsEnd(const char *p, const char *limit)
{
    int depth = 0, pdepth = 0;

    while (p < limit) {
	char c = *p;

	if (c == '\\') {
	    p += 2;
	    continue;
	}
	if (c == '"') {
	    for (p++; p < limit && *p != '"'; p++) {
		if (*p == '\\') {
		    p++;
		}
	    }
	    if (p >= limit) {
		return NULL;
	    }
	    p++;
	    continue;
	}
	if (c == '{') {
	    depth++;
	} else if (c == '}') {
	    depth--;
	} else if (c == '(' && depth <= 0) {
	    pdepth++;
	} else if (c == ')' && depth <= 0) {
	    if (pdepth == 0) {
		return p;
	    }
	    pdepth--;
	}
	p++;
    }
    return NULL;
}

/* --------------------------------------------------------------------
 * ParseTypeLexeme --
 *
 *	Analyse UN lexème au début de la chaîne, sans lire plus de numBytes
 *	octets. expectValue vaut 1 juste après un "=" : un mot nu y est alors
 *	une VALEUR (0, -1.5, red), et "{" ouvre une valeur entre accolades,
 *	pas un groupe.
 *
 *	Pour "}" le nom collé est lu avec le lexème et rendu dans *literalPtr
 *	(NULL s'il n'y en a pas).
 *
 *	Pour un mot nu suivi de "(" COLLÉ, les arguments (le texte entre les
 *	parenthèses) sont rendus dans *argsPtr ; sinon *argsPtr vaut NULL.
 *
 * Résultat : le nombre d'octets lus. Pour QUOTED et BRACED, ParseType
 *	recalcule la longueur avec Tcl_ParseQuotedString / Tcl_ParseBraces.
 * -------------------------------------------------------------------- */

/* $nom, ${nom}, $::ns::nom, $a(i) : un jeton variable, comme dans une
 * expression ; "$" suivi d'un chiffre ou de rien reste un texte. */

static int
IsVariableStart(const char *s, Tcl_Size n)
{
    if (n < 2 || s[0] != '$') {
	return 0;
    }
    return (TclTypeIsNameChar(s[1]) && !isdigit(UCHAR(s[1])))
	    || s[1] == '{' || (n > 2 && s[1] == ':' && s[2] == ':');
}

/* $nom : référence à un paramètre (de type, en position de type). */

static int
IsParamRef(const char *start, Tcl_Size numBytes)
{
    return numBytes > 1 && *start == '$' && TclTypeIsNameChar(start[1])
	    && !isdigit(UCHAR(start[1]));
}

static Tcl_Size
ParseTypeLexeme(
    const char *start,		/* Début du lexème. */
    Tcl_Size numBytes,		/* Nombre d'octets disponibles. */
    int expectValue,		/* 1 si le lexème précédent est "=". */
    unsigned char *lexemePtr,	/* Reçoit le code du lexème. */
    Tcl_Obj **literalPtr,	/* Reçoit le texte (type, valeur ou nom). */
    Tcl_Obj **argsPtr)		/* Reçoit les arguments de mot(args). */
{
    const char *end;
    unsigned char byte;

    if (literalPtr != NULL) {
	*literalPtr = NULL;
    }
    if (argsPtr != NULL) {
	*argsPtr = NULL;
    }
    if (numBytes == 0) {
	*lexemePtr = END;
	return 0;
    }
    byte = UCHAR(*start);

    if (expectValue) {
	if (byte == '[') {
	    *lexemePtr = SCRIPT;
	    return 1;
	}
	if (IsVariableStart(start, numBytes)) {
	    *lexemePtr = VARIABLE;
	    return 1;
	}
	if (byte == '"') {
	    *lexemePtr = QUOTED;
	    return 1;
	}
	if (byte == '{') {
	    *lexemePtr = BRACED;
	    return 1;
	}
	end = start;
	while ((end < start + numBytes) && IsValueChar(*end)) {
	    end++;
	}
	if (end > start) {
	    *lexemePtr = VALUEWORD;
	    if (literalPtr != NULL) {
		*literalPtr = Tcl_NewStringObj(start, end - start);
	    }
	    return end - start;
	}
	/* Pas de valeur : ";" "," "}" ou fin. ParseType signalera
	 * l'opérande manquant. */
    }

    if (byte == '?' && numBytes > 1 && start[1] == '=') {
	/* "?=" : synonyme de "=" (même écriture que pour dict(z?=0)) */

	*lexemePtr = ASSIGN;
	return 2;
    }

    if (byte == ':' && numBytes > 2 && start[1] == ':'
	    && TclTypeIsNameChar(start[2])) {
	/* v16u : ::geom::point, un nom qualifié absolu */
	end = start + 2 + TclTypeNameSpan(start + 2, start + numBytes);
	*lexemePtr = BAREWORD;
	if ((end < start + numBytes) && (*end == '(')) {
	    const char *close = TclTypeFindArgsEnd(end + 1, start + numBytes);
	    Tcl_Size ms;

	    if (close == NULL) {
		*lexemePtr = UNCLOSED;
		return end - start + 1;
	    }
	    if (argsPtr != NULL) {
		*argsPtr = Tcl_NewStringObj(end + 1, close - end - 1);
	    }
	    ms = MemberSpan(close + 1, start + numBytes);
	    if (literalPtr != NULL) {
		/* v18b : T(args)/v, le nom suivi de ses membres */
		*literalPtr = Tcl_NewStringObj(start, end - start);
		Tcl_AppendToObj(*literalPtr, close + 1, ms);
	    }
	    return close + 1 + ms - start;
	}
	end += MemberSpan(end, start + numBytes);
	if (literalPtr != NULL) {
	    *literalPtr = Tcl_NewStringObj(start, end - start);
	}
	return end - start;
    }

    if (!IsParamRef(start, numBytes) && (byte < sizeof(Lexeme))
	    && (Lexeme[byte] != 0)
	    && !(byte == '*' && numBytes > 1 && start[1] == '(')) {
	*lexemePtr = Lexeme[byte];
	if (*lexemePtr == CLOSE_BRACE) {
	    /* Le nom, s'il y en a un, est COLLÉ à l'accolade fermante. */

	    end = start + 1;
	    if ((end + 1 < start + numBytes) && (*end == '-')
		    && TclTypeIsNameChar(end[1]) && !isdigit(UCHAR(end[1]))) {
		end++;			/* v16q : {int}-index, une option */
	    }
	    while ((end < start + numBytes) && TclTypeIsNameChar(*end)) {
		end++;
	    }
	    /* v16y : un champ variadique, {T}args... ("..." après un nom de
	     * champ était une erreur) */
	    if ((end > start + 1) && (end + 3 <= start + numBytes)
		    && memcmp(end, "...", 3) == 0
		    && (end + 3 == start + numBytes || !(end[3] == '.'
		    || TclTypeIsNameChar(end[3])))) {
		end += 3;
	    }
	    if ((end > start + 1) && (literalPtr != NULL)) {
		*literalPtr = Tcl_NewStringObj(start + 1, end - start - 1);
	    }
	    return end - start;
	}
	return 1;
    }

    if (byte == '#') {
	Tcl_Size size;

	for (size = 0; (size < numBytes) && (start[size] != '\n'); size++) {
	    /* vide */
	}
	*lexemePtr = COMMENT;
	return size;
    }

    if (byte == '*' && numBytes > 1 && start[1] == '(') {
	/* *(ORIGINE,REPR,options) : le constructeur de lien */

	const char *close = TclTypeFindArgsEnd(start + 2, start + numBytes);

	*lexemePtr = BAREWORD;
	if (literalPtr != NULL) {
	    *literalPtr = Tcl_NewStringObj("*", 1);
	}
	if (close == NULL) {
	    *lexemePtr = UNCLOSED;
	    return 2;
	}
	if (argsPtr != NULL) {
	    *argsPtr = Tcl_NewStringObj(start + 2, close - start - 2);
	}
	return close + 1 - start;
    }

    if (TclTypeIsNameChar(byte) || IsParamRef(start, numBytes)) {
	end = start + (byte == '$');
	if (byte == '$') {
	    while ((end < start + numBytes) && TclTypeIsNameChar(*end)) {
		end++;
	    }
	} else {
	    /* v16u : geom::point */
	    end += TclTypeNameSpan(end, start + numBytes);
	}
	*lexemePtr = BAREWORD;
	if ((end < start + numBytes) && (*end == '(')) {
	    /* mot(arguments) : l'arité d'une collection */

	    const char *close = TclTypeFindArgsEnd(end + 1, start + numBytes);
	    Tcl_Size ms;

	    if (close == NULL) {
		*lexemePtr = UNCLOSED;
		return end - start + 1;
	    }
	    if (argsPtr != NULL) {
		*argsPtr = Tcl_NewStringObj(end + 1, close - end - 1);
	    }
	    ms = (byte == '$') ? 0 : MemberSpan(close + 1, start + numBytes);
	    if (literalPtr != NULL) {
		/* v18b : T(args)/v, le nom suivi de ses membres */
		*literalPtr = Tcl_NewStringObj(start, end - start);
		Tcl_AppendToObj(*literalPtr, close + 1, ms);
	    }
	    return close + 1 + ms - start;
	}
	if (byte != '$' || 1) {
	    /* v18b : temp/celsius, $T/v : les membres font partie du mot */
	    end += MemberSpan(end, start + numBytes);
	}
	if (literalPtr != NULL) {
	    *literalPtr = Tcl_NewStringObj(start, end - start);
	}
	return end - start;
    }

    *lexemePtr = INVALID;
    return 1;
}

/* --------------------------------------------------------------------
 * ParseQuotedOrBraced --
 *
 *	Une valeur "..." ou {...} : on s'appuie sur Tcl_ParseQuotedString et
 *	Tcl_ParseBraces, comme ParseExpr pour ses mots, puis on exige que le
 *	mot soit connu à la compilation (aucune substitution).
 * -------------------------------------------------------------------- */

static int
ParseQuotedOrBraced(
    Tcl_Interp *interp,
    const char *start,
    Tcl_Size numBytes,
    int lexeme,			/* QUOTED ou BRACED */
    Tcl_Obj **valuePtr,		/* Reçoit la valeur (refcount 0). */
    Tcl_Size *scannedPtr,	/* Reçoit le nombre d'octets lus. */
    Tcl_Obj **msgPtr,
    const char **errCodePtr)
{
    Tcl_Parse parse;
    Tcl_Token *tokenPtr;
    const char *end = start;
    Tcl_Obj *literal;
    int code;

    TclParseInit(interp, start, numBytes, &parse);
    TclGrowParseTokenArray(&parse, 2);
    tokenPtr = parse.tokenPtr;
    tokenPtr->type = TCL_TOKEN_WORD;
    tokenPtr->start = start;
    parse.numTokens++;

    if (lexeme == QUOTED) {
	code = Tcl_ParseQuotedString(NULL, start, numBytes, &parse, 1, &end);
    } else {
	code = Tcl_ParseBraces(NULL, start, numBytes, &parse, 1, &end);
    }
    if (code != TCL_OK) {
	*msgPtr = Tcl_ObjPrintf((lexeme == QUOTED)
		? "missing close-quote" : "missing close-brace in value");
	*errCodePtr = "UNBALANCED";
	*scannedPtr = 1;
	Tcl_FreeParse(&parse);
	return TCL_ERROR;
    }

    tokenPtr = parse.tokenPtr;
    tokenPtr->size = end - start;
    tokenPtr->numComponents = parse.numTokens - 1;
    TclNewObj(literal);
    if (!TclWordKnownAtCompileTime(tokenPtr, literal)) {
	TclDiscard(literal);
	*msgPtr = Tcl_ObjPrintf("substitutions are not allowed in a type "
		"definition");
	*errCodePtr = "SUBST";
	*scannedPtr = end - start;
	Tcl_FreeParse(&parse);
	return TCL_ERROR;
    }
    Tcl_FreeParse(&parse);
    *valuePtr = literal;
    *scannedPtr = end - start;
    return TCL_OK;
}

/* --------------------------------------------------------------------
 * ParseScriptWord, ParseVariableWord --
 *
 *	Les jetons « script » et « variable » d'un défaut, lus par l'analyseur
 *	de Tcl comme le fait ParseExpr pour [commande] et $variable :
 *	Tcl_ParseCommand (en mode imbriqué : un "]" non apparié termine) et
 *	Tcl_ParseVarName. Le texte est conservé tel quel : il est évalué à
 *	chaque construction d'une valeur, jamais à la définition du type.
 * -------------------------------------------------------------------- */

static int
ParseScriptWord(
    const char *start,		/* sur le "[" */
    Tcl_Size numBytes,
    Tcl_Obj **valuePtr,		/* le texte entre les crochets (refcount 0) */
    Tcl_Size *scannedPtr,	/* octets lus, crochets compris */
    Tcl_Obj **msgPtr,
    const char **errCodePtr)
{
    const char *p = start + 1, *end = start + numBytes;

    while (p < end) {
	Tcl_Parse parse;
	int code, closed;

	code = Tcl_ParseCommand(NULL, p, end - p, 1, &parse);
	if (code != TCL_OK) {
	    *msgPtr = Tcl_ObjPrintf(parse.incomplete
		    ? "missing close-bracket in the default script"
		    : "syntax error in the default script");
	    *errCodePtr = parse.incomplete ? "UNBALANCED" : "SCRIPT";
	    *scannedPtr = 1;
	    Tcl_FreeParse(&parse);
	    return TCL_ERROR;
	}
	closed = (parse.term < end) && (*parse.term == ']');
	if (closed) {
	    *valuePtr = Tcl_NewStringObj(start + 1, parse.term - start - 1);
	    *scannedPtr = parse.term + 1 - start;
	    Tcl_FreeParse(&parse);
	    return TCL_OK;
	}
	p = parse.commandStart + parse.commandSize;
	Tcl_FreeParse(&parse);
    }
    *msgPtr = Tcl_ObjPrintf("missing close-bracket in the default script");
    *errCodePtr = "UNBALANCED";
    *scannedPtr = 1;
    return TCL_ERROR;
}

static int
ParseVariableWord(
    const char *start,		/* sur le "$" */
    Tcl_Size numBytes,
    Tcl_Obj **valuePtr,		/* le texte source "$...", refcount 0 */
    Tcl_Size *scannedPtr,
    Tcl_Obj **msgPtr,
    const char **errCodePtr)
{
    Tcl_Parse parse;

    if (Tcl_ParseVarName(NULL, start, numBytes, &parse, 0) != TCL_OK
	    || parse.numTokens < 2
	    || parse.tokenPtr[0].type != TCL_TOKEN_VARIABLE) {
	Tcl_FreeParse(&parse);
	*msgPtr = Tcl_ObjPrintf("invalid variable reference");
	*errCodePtr = "VARIABLE";
	*scannedPtr = 1;
	return TCL_ERROR;
    }
    *scannedPtr = parse.tokenPtr[0].size;
    *valuePtr = Tcl_NewStringObj(start, parse.tokenPtr[0].size);
    Tcl_FreeParse(&parse);
    return TCL_OK;
}

static int VariableDefault(Tcl_Interp *interp, const TypeEnv *envPtr,
	Tcl_Obj *ref, Tcl_Obj **defvalPtr, Tcl_Obj **defcmdPtr);

/* --------------------------------------------------------------------
 * AppendTypeContext --
 *
 *	Ajoute au message la citation du texte autour de l'erreur, avec la
 *	marque _@_ quand l'erreur est une position (comme ParseExpr).
 * -------------------------------------------------------------------- */

static void
AppendTypeContext(
    Tcl_Obj *msg,
    const char *text,
    const char *textEnd,
    const char *start,
    Tcl_Size scanned,
    int insertMark,
    const char *mark,
    Tcl_Size limit)
{
    const char *from = ((start - text) > limit) ? start - limit + 3 : text;
    const char *after = start + scanned;
    const char *to = ((textEnd - after) > limit) ? after + limit - 3 : textEnd;

    if (scanned > limit) {
	scanned = limit - 3;
    }
    Tcl_AppendPrintfToObj(msg, "\nin type \"%s%.*s%.*s%s%.*s%s\"",
	    (from > text) ? "..." : "", (int) (start - from), from,
	    (int) scanned, start, insertMark ? mark : "",
	    (int) (to - after), after, (to < textEnd) ? "..." : "");
}

/*
 * Tolérance du ";" : un séparateur de produit au début, à la fin d'un
 * groupe ou du texte, ou répété (";;"), est ignoré, comme les instructions
 * vides d'un script Tcl. TrailingSemi regarde ce qui suit un ";" : après
 * les blancs, les ";" et les commentaires, vient-il la fin du texte ou un
 * "}" ?
 */

static int
TrailingSemi(const char *p, Tcl_Size n)
{
    while (1) {
	unsigned char lex;
	Tcl_Size used = TclParseAllWhiteSpace(p, n);

	p += used;
	n -= used;
	if (n > 0 && *p == ';') {
	    p++;
	    n--;
	    continue;
	}
	used = ParseTypeLexeme(p, n, 0, &lex, NULL, NULL);
	if (lex == COMMENT) {
	    p += used;
	    n -= used;
	    continue;
	}
	return (lex == END) || (lex == CLOSE_BRACE);
    }
}

/* --------------------------------------------------------------------
 * ParseType --
 *
 *	Analyse le texte d'un type et construit l'arbre d'opérateurs, la liste
 *	des types, la liste des noms et la liste des valeurs. L'appelant passe
 *	trois listes vides.
 *
 * Résultat :
 *	TCL_OK avec *opTreePtr rempli (à libérer par Tcl_Free), ou TCL_ERROR
 *	et un message dans interp si interp != NULL.
 * -------------------------------------------------------------------- */

static int
ParseType(
    Tcl_Interp *interp,		/* Pour les messages d'erreur. */
    const char *start,		/* Début du texte. */
    Tcl_Size numBytes,		/* Longueur du texte. */
    OpNode **opTreePtr,		/* Reçoit l'arbre alloué. */
    Tcl_Obj *typeList,		/* Reçoit les opérandes de type. */
    Tcl_Obj *nameList,		/* Reçoit les noms collés après "}". */
    Tcl_Obj *valueList,		/* Reçoit les opérandes de valeur. */
    Tcl_Obj *argList)		/* Reçoit les arguments de mot(args). */
{
    OpNode *nodes = NULL;
    unsigned int nodesAvailable = 64;
    unsigned int nodesUsed = 0;
    Tcl_Size scanned = 0;
    int lastParsed;		/* Dernier lexème : index d'opérateur, ou un
				 * code OperandTypes. */
    int incomplete;		/* Sommet de la pile des arbres incomplets. */
    int complete = OT_EMPTY;	/* Arbre complet courant. */
    const char *const text = start;
    const char *const textEnd = start + numBytes;
    Tcl_Obj *literal = NULL;
    Tcl_Obj *args = NULL;
    Tcl_Obj *msg = NULL;
    const char *errCode = NULL;
    const char *const mark = "_@_";
    int insertMark = 0;
    const Tcl_Size limit = 25;

    nodes = (OpNode *) Tcl_AttemptAlloc(nodesAvailable * sizeof(OpNode));
    if (nodes == NULL) {
	msg = Tcl_ObjPrintf("not enough memory to parse type");
	errCode = "NOMEM";
	goto error;
    }

    /* Le noeud START, racine de l'arbre. */

    nodes->lexeme = START;
    nodes->precedence = prec[START];
    nodes->mark = MARK_RIGHT;
    incomplete = lastParsed = nodesUsed;
    nodesUsed++;

    while (1) {
	OpNode *nodePtr;
	unsigned char lexeme;
	int expectValue;

	/* Chaque passage ajoute au plus un OpNode. */

	if (nodesUsed >= nodesAvailable) {
	    unsigned int size = nodesUsed * 2;
	    OpNode *newPtr = (OpNode *) Tcl_AttemptRealloc(nodes,
		    size * sizeof(OpNode));

	    if (newPtr == NULL) {
		msg = Tcl_ObjPrintf("not enough memory to parse type");
		errCode = "NOMEM";
		goto error;
	    }
	    nodesAvailable = size;
	    nodes = newPtr;
	}
	nodePtr = nodes + nodesUsed;

	scanned = TclParseAllWhiteSpace(start, numBytes);
	start += scanned;
	numBytes -= scanned;

	/* Après "=", un mot nu est une valeur. */

	expectValue = IsOperator(lastParsed)
		&& (nodes[lastParsed].lexeme == ASSIGN);
	literal = NULL;
	args = NULL;
	scanned = ParseTypeLexeme(start, numBytes, expectValue, &lexeme,
		&literal, &args);

	/* Catégorise les lexèmes ambigus d'après le contexte. */

	if ((NODE_TYPE & lexeme) == 0) {
	    switch (lexeme) {
	    case COMMENT:
		start += scanned;
		numBytes -= scanned;
		continue;
	    case INVALID:
		msg = Tcl_ObjPrintf("invalid character \"%.*s\"",
			(int) scanned, start);
		errCode = "BADCHAR";
		goto error;
	    case UNCLOSED:
		msg = Tcl_ObjPrintf("missing close-parenthesis");
		errCode = "UNBALANCED";
		goto error;
	    case BAREWORD:
		lexeme = TYPEWORD;
		break;
	    }
	}

	if (lexeme == PRODUCT) {
	    int skip = 0;

	    if (IsOperator(lastParsed)
		    && ((nodes[lastParsed].lexeme == START)
		    || (nodes[lastParsed].lexeme == OPEN_BRACE)
		    || (nodes[lastParsed].lexeme == PRODUCT))) {
		skip = 1;		/* ";" initial ou répété */
	    } else if (TrailingSemi(start + scanned, numBytes - scanned)) {
		skip = 1;		/* ";" final */
	    }
	    if (skip) {
		start += scanned;
		numBytes -= scanned;
		continue;
	    }
	}

	switch (NODE_TYPE & lexeme) {
	case LEAF: {
	    /*
	     * Une feuille range un texte dans la liste de son espèce. Aucun
	     * OpNode n'est rempli.
	     */

	    Tcl_Obj *value = NULL;

	    /* Une feuille juste après autre chose qu'un opérateur : erreur
	     * (c'est aussi le cas d'un nom séparé de "}" par un blanc). */

	    if (NotOperator(lastParsed)) {
		msg = Tcl_ObjPrintf("missing operator at %s", mark);
		errCode = "MISSING";
		scanned = 0;
		insertMark = 1;
		goto error;
	    }

	    switch (lexeme) {
	    case TYPEWORD:
		Tcl_ListObjAppendElement(NULL, typeList, literal);
		literal = NULL;
		if (args != NULL) {
		    Tcl_ListObjAppendElement(NULL, argList, args);
		    args = NULL;
		    complete = lastParsed = OT_TYPEARGS;
		} else {
		    complete = lastParsed = OT_TYPE;
		}
		break;
	    case VALUEWORD:
		Tcl_ListObjAppendElement(NULL, valueList, literal);
		literal = NULL;
		complete = lastParsed = OT_VALUE;
		break;
	    case QUOTED:
	    case BRACED:
		if (ParseQuotedOrBraced(interp, start, numBytes, lexeme,
			&value, &scanned, &msg, &errCode) != TCL_OK) {
		    goto error;
		}
		Tcl_ListObjAppendElement(NULL, valueList, value);
		complete = lastParsed = OT_VALUE;
		break;
	    case SCRIPT:
		if (ParseScriptWord(start, numBytes, &value, &scanned,
			&msg, &errCode) != TCL_OK) {
		    goto error;
		}
		Tcl_ListObjAppendElement(NULL, valueList, value);
		complete = lastParsed = OT_SCRIPT;
		break;
	    case VARIABLE:
		if (ParseVariableWord(start, numBytes, &value, &scanned,
			&msg, &errCode) != TCL_OK) {
		    goto error;
		}
		Tcl_ListObjAppendElement(NULL, valueList, value);
		complete = lastParsed = OT_VARIABLE;
		break;
	    }
	    break;
	}

	case UNARY:

	    /* "{" doit suivre un opérateur (ou START). */

	    if (NotOperator(lastParsed)) {
		msg = Tcl_ObjPrintf("missing operator at %s", mark);
		errCode = "MISSING";
		scanned = 0;
		insertMark = 1;
		goto error;
	    }
	    nodePtr->lexeme = lexeme;
	    nodePtr->precedence = prec[lexeme];
	    nodePtr->mark = MARK_RIGHT;

	    /* Nouvel arbre incomplet : on l'empile. */

	    nodePtr->prev = incomplete;
	    incomplete = lastParsed = nodesUsed;
	    nodesUsed++;
	    break;

	case BINARY: {
	    OpNode *incompletePtr;
	    unsigned char precedence = prec[lexeme];

	    /* Un binaire juste après un opérateur : il manque un opérande. */

	    if (IsOperator(lastParsed)) {
		if ((lexeme == CLOSE_BRACE)
			&& (nodePtr[-1].lexeme == OPEN_BRACE)) {
		    msg = Tcl_ObjPrintf("empty group at %s", mark);
		    scanned = 0;
		    insertMark = 1;
		    errCode = "EMPTY";
		    goto error;
		}
		if (nodePtr[-1].precedence > precedence) {
		    if (nodePtr[-1].lexeme == OPEN_BRACE) {
			msg = Tcl_ObjPrintf("unbalanced open brace");
			errCode = "UNBALANCED";
		    } else if (nodePtr[-1].lexeme == START) {
			msg = Tcl_ObjPrintf("empty type expression");
			errCode = "EMPTY";
		    }
		} else if (lexeme == CLOSE_BRACE) {
		    msg = Tcl_ObjPrintf("unbalanced close brace");
		    errCode = "UNBALANCED";
		}
		if (msg == NULL) {
		    msg = Tcl_ObjPrintf("missing operand at %s", mark);
		    scanned = 0;
		    insertMark = 1;
		    errCode = "MISSING";
		}
		goto error;
	    }

	    /*
	     * Ici l'arbre se referme. On a une pile d'arbres incomplets en
	     * attente d'un opérande droit, puis un arbre complet, puis le
	     * binaire qu'on vient de lire. Selon les précédences, l'arbre
	     * complet devient l'opérande droit du dernier incomplet (et on
	     * recommence) ou l'opérande gauche du nouvel opérateur.
	     */

	    while (1) {
		incompletePtr = nodes + incomplete;

		if (incompletePtr->precedence < precedence) {
		    break;
		}

		if (incompletePtr->precedence == precedence) {
		    /* "." est associatif à droite, comme EXPON. */

		    if (lexeme == NEST) {
			break;
		    }
		}

		/* Les accolades doivent s'apparier. */

		if ((incompletePtr->lexeme == OPEN_BRACE)
			&& (lexeme != CLOSE_BRACE)) {
		    msg = Tcl_ObjPrintf("unbalanced open brace");
		    errCode = "UNBALANCED";
		    goto error;
		}

		/* L'opérande droit de "=" est une valeur. */

		if ((incompletePtr->lexeme == ASSIGN)
			&& !IsValueCode(complete)) {
		    msg = Tcl_ObjPrintf("the right operand of \"=\" must be "
			    "a value, before %s", mark);
		    scanned = 0;
		    insertMark = 1;
		    errCode = "ASSIGN";
		    goto error;
		}

		/* Une valeur n'est pas un opérande de ".". */

		if ((incompletePtr->lexeme == NEST) && IsValueCode(complete)) {
		    msg = Tcl_ObjPrintf("a value cannot be an operand of "
			    "\".\", before %s", mark);
		    scanned = 0;
		    insertMark = 1;
		    errCode = "NEST";
		    goto error;
		}

		/* Rattache l'arbre complet comme opérande droit. */

		incompletePtr->right = complete;
		if (IsOperator(complete)) {
		    nodes[complete].parent = incomplete;
		}

		if (incompletePtr->lexeme == START) {
		    /* L'arbre START est complet : on a fini. */

		    *opTreePtr = nodes;
		    return TCL_OK;
		}

		/* Cet incomplet devient le complet ; on le dépile. */

		complete = incomplete;
		incomplete = incompletePtr->prev;

		/* "}" ne referme qu'une "{". */

		if (incompletePtr->lexeme == OPEN_BRACE) {
		    break;
		}
	    }

	    /* Les accolades doivent s'apparier. */

	    if (lexeme == CLOSE_BRACE) {
		if (incompletePtr->lexeme != OPEN_BRACE) {
		    msg = Tcl_ObjPrintf("unbalanced close brace");
		    errCode = "UNBALANCED";
		    goto error;
		}

		/*
		 * Contrairement à ")", "}" crée un noeud : le groupe
		 * "{...}nom". Son opérande gauche est le noeud "{" (dont
		 * l'opérande est l'intérieur), son opérande droit le nom
		 * collé (OT_NAME) ou rien (OT_EMPTY). Le groupe est un arbre
		 * COMPLET : il n'est pas empilé.
		 */

		nodePtr->lexeme = lexeme;
		nodePtr->precedence = precedence;
		nodePtr->mark = MARK_LEFT;
		nodePtr->left = complete;
		nodes[complete].parent = nodesUsed;
		if (literal != NULL) {
		    Tcl_ListObjAppendElement(NULL, nameList, literal);
		    literal = NULL;
		    nodePtr->right = OT_NAME;
		} else {
		    nodePtr->right = OT_EMPTY;
		}
		complete = nodesUsed;
		lastParsed = nodePtr->right;	/* un opérande : un binaire
						 * doit suivre */
		nodesUsed++;
		break;
	    }

	    /* Contrôles sur l'opérande gauche. */

	    if (lexeme == ASSIGN) {
		if (NotOperator(complete)
			|| (nodes[complete].lexeme != CLOSE_BRACE)
			|| (nodes[complete].right != OT_NAME)) {
		    msg = Tcl_ObjPrintf("the left operand of \"=\" must be a "
			    "named field {type}name, before %s", mark);
		    scanned = 0;
		    insertMark = 1;
		    errCode = "ASSIGN";
		    goto error;
		}
	    }
	    if ((lexeme == NEST) && IsValueCode(complete)) {
		msg = Tcl_ObjPrintf("a value cannot be an operand of \".\", "
			"before %s", mark);
		scanned = 0;
		insertMark = 1;
		errCode = "NEST";
		goto error;
	    }
	    /* Relie l'arbre complet comme opérande gauche du nouveau noeud. */

	    nodePtr->lexeme = lexeme;
	    nodePtr->precedence = precedence;
	    nodePtr->mark = MARK_LEFT;
	    nodePtr->left = complete;
	    if (IsOperator(complete)) {
		nodes[complete].parent = nodesUsed;
	    }

	    /* Opérande droit manquant : nouvel arbre incomplet. */

	    nodePtr->prev = incomplete;
	    incomplete = lastParsed = nodesUsed;
	    nodesUsed++;
	    break;
	}
	}

	/* Avance après le lexème. */

	start += scanned;
	numBytes -= scanned;
    }

    /* On n'arrive ici qu'en cas d'erreur. */

  error:
    if (literal != NULL) {
	TclDiscard(literal);
    }
    if (args != NULL) {
	TclDiscard(args);
    }
    if (nodes != NULL) {
	Tcl_Free(nodes);
    }
    if (interp == NULL) {
	if (msg != NULL) {
	    TclDiscard(msg);
	}
    } else {
	if (msg == NULL) {
	    msg = Tcl_ObjPrintf("syntax error in type");
	}
	AppendTypeContext(msg, text, textEnd, start, scanned, insertMark,
		mark, limit);
	Tcl_SetObjResult(interp, msg);
	if (errCode != NULL) {
	    Tcl_SetErrorCode(interp, "TCL", "PARSE", "TYPE", errCode,
		    (char *) NULL);
	}
    }
    return TCL_ERROR;
}

/* --------------------------------------------------------------------
 * La pile d'opérandes de TclCompileTypeTree
 *
 *	L'analogue de la pile d'évaluation du bytecode : les feuilles y
 *	poussent leur valeur, chaque opérateur dépile ses opérandes et
 *	repousse son résultat.
 * -------------------------------------------------------------------- */

enum { VK_LITERAL = 0, VK_SCRIPT, VK_VARIABLE };

typedef enum {
    SK_TYPE,			/* un type résolu */
    SK_VALUE,			/* une valeur (littéral ou défaut) */
    SK_NAME,			/* un nom collé à "}" ; obj NULL s'il manque */
    SK_FIELD,			/* un champ {type}nom, avec défaut éventuel */
    SK_COMP,			/* un produit ou une somme en construction */
    SK_CTOR			/* list(...) ou dict(...) en attente de son
				 * type d'éléments (le "." qui suit) */
} ItemKind;

typedef struct TypeItem {
    ItemKind kind;
    TclType *type;		/* SK_TYPE, SK_FIELD */
    Tcl_Obj *obj;		/* SK_VALUE : valeur ; SK_NAME, SK_FIELD : nom */
    Tcl_Obj *defval;		/* SK_FIELD : valeur par défaut, ou NULL */
    Tcl_Obj *defcmd;		/* SK_FIELD : script du défaut, ou NULL */
    int vkind;			/* SK_VALUE : VK_LITERAL, VK_SCRIPT, VK_VARIABLE */
    TclTypeKind comp;		/* SK_COMP : TCLT_PRODUCT ou TCLT_SUM */
    int isUnion;		/* SK_COMP somme : "|" (union) plutôt que "," */
    TclTypeField *fields;	/* SK_COMP : éléments accumulés */
    Tcl_Size n, cap;
    Tcl_Size arity;		/* SK_CTOR liste : nombre d'éléments */
    int lenRange;		/* v17g : list(LO:HI) */
    Tcl_Size lenMin, lenMax;
    TclDictKey *dkeys;		/* SK_CTOR dict : clés admises */
    Tcl_Size nd;
    TclBinDyn *dyn;		/* SK_CTOR list : nombre lu dans le fichier */
    const char *atExpr;		/* SK_CTOR at : position (partagée) */
    TclBinLink *link;		/* SK_CTOR * : le lien (partagé) */
} TypeItem;

#define ITEMS(env)	((TypeItem *) (env)->stack)

static TypeItem *
PushItem(TypeEnv *envPtr, ItemKind kind)
{
    TypeItem *it;

    if (envPtr->nStack == envPtr->capStack) {
	envPtr->capStack = envPtr->capStack ? 2 * envPtr->capStack : 16;
	envPtr->stack = Tcl_Realloc(envPtr->stack,
		envPtr->capStack * sizeof(TypeItem));
    }
    it = ITEMS(envPtr) + envPtr->nStack++;
    memset(it, 0, sizeof(*it));
    it->kind = kind;
    return it;
}

/* Dépile : le résultat appartient à l'appelant, qui doit le libérer. */

static TypeItem
PopItem(TypeEnv *envPtr)
{
    return ITEMS(envPtr)[--envPtr->nStack];
}

static void
ReleaseItem(TypeItem *it)
{
    if (it->obj != NULL) {
	Tcl_DecrRefCount(it->obj);
    }
    if (it->defval != NULL) {
	Tcl_DecrRefCount(it->defval);
    }
    if (it->defcmd != NULL) {
	Tcl_DecrRefCount(it->defcmd);
    }
    if (it->fields != NULL) {
	TclTypesFreeFields(it->fields, it->n);
    }
    if (it->dkeys != NULL) {
	TclTypesFreeKeys(it->dkeys, it->nd);
    }
    memset(it, 0, sizeof(*it));
}

static void
ClearStack(TypeEnv *envPtr)
{
    while (envPtr->nStack > 0) {
	TypeItem it = PopItem(envPtr);

	ReleaseItem(&it);
    }
    if (envPtr->stack != NULL) {
	Tcl_Free(envPtr->stack);
	envPtr->stack = NULL;
    }
    envPtr->capStack = 0;
}

static void
SetRef(Tcl_Obj **slot, Tcl_Obj *obj)
{
    *slot = obj;
    if (obj != NULL) {
	Tcl_IncrRefCount(obj);
    }
}

/* Ajoute un élément à un produit ou à une somme en construction. */

static TclTypeField *
NewElement(TypeItem *comp)
{
    if (comp->n == comp->cap) {
	comp->cap = comp->cap ? 2 * comp->cap : 4;
	comp->fields = (TclTypeField *) Tcl_Realloc(comp->fields,
		comp->cap * sizeof(TclTypeField));
    }
    memset(comp->fields + comp->n, 0, sizeof(TclTypeField));
    return comp->fields + comp->n++;
}

static int
AddElement(Tcl_Interp *interp, TypeItem *comp, const TypeItem *item)
{
    TclTypeField *f;

    if (comp->comp == TCLT_PRODUCT) {
	if (item->kind != SK_FIELD) {
	    ERR(interp, "SYNTAX", "a product field must be written "
		    "{type}name");
	    return TCL_ERROR;
	}
	f = NewElement(comp);
	SetRef(&f->name, item->obj);
	f->type = item->type;
	SetRef(&f->defval, item->defval);
	SetRef(&f->defcmd, item->defcmd);
	return TCL_OK;
    }

    /* Somme */

    switch (item->kind) {
    case SK_VALUE:			/* littéral d'énumération */
	f = NewElement(comp);
	SetRef(&f->literal, item->obj);
	return TCL_OK;
    case SK_TYPE:			/* variante sans nom */
	f = NewElement(comp);
	f->type = item->type;
	return TCL_OK;
    case SK_FIELD:			/* variante nommée */
	if (item->defval != NULL || item->defcmd != NULL) {
	    ERR(interp, "SYNTAX", "a sum variant cannot have a default "
		    "value");
	    return TCL_ERROR;
	}
	f = NewElement(comp);
	SetRef(&f->name, item->obj);
	f->type = item->type;
	return TCL_OK;
    default:
	ERR(interp, "SYNTAX", "invalid sum variant");
	return TCL_ERROR;
    }
}

/* --------------------------------------------------------------------
 * Arguments d'une collection : list(2), dict(x, y?, z?=0)
 * -------------------------------------------------------------------- */

static const char *
SkipSpace(const char *p, const char *end)
{
    while (p < end && isspace(UCHAR(*p))) {
	p++;
    }
    return p;
}

/* Un entier naturel. */

static int
ParseNatural(const char *text, Tcl_Size len, Tcl_Size *valuePtr)
{
    char buf[32];
    char *endp;
    long v;

    if (len <= 0 || len >= (Tcl_Size) sizeof(buf)) {
	return TCL_ERROR;
    }
    memcpy(buf, text, len);
    buf[len] = '\0';
    if (!isdigit(UCHAR(buf[0]))) {
	return TCL_ERROR;
    }
    v = strtol(buf, &endp, 10);
    if (*endp != '\0' || v < 0) {
	return TCL_ERROR;
    }
    *valuePtr = (Tcl_Size) v;
    return TCL_OK;
}

/*
 * list(N) : exactement N éléments. list() est une erreur. N est un naturel,
 * ou un paramètre entier (list($i)) dans le corps d'un type
 * paramétré.
 */

static int
ParseListArity(Tcl_Interp *interp, const TypeEnv *envPtr, const char *text,
	Tcl_Size len, Tcl_Size *arityPtr, TclBinDyn **dynPtr)
{
    const char *p = SkipSpace(text, text + len), *end = text + len;
    const char *name = NULL;
    Tcl_Size nameLen = 0;

    while (end > p && isspace(UCHAR(end[-1]))) {
	end--;
    }
    if (p == end) {
	ERR(interp, "ARITY", "list needs a size: write list(2)");
	return TCL_ERROR;
    }
    if (*p == '$') {
	name = p + 1;
	nameLen = end - name;
    }
    if (name != NULL
	    && TclTypeFindParam(envPtr->params, name, nameLen) == NULL) {
	/* $champ, $champ - 1 ... : le nombre est lu dans le fichier */

	Tcl_WideInt n;
	int z;

	return TclTypesParseSize(interp, envPtr->d, "list", p, end - p, 0, NULL,
		&n, &z, dynPtr);
    }
    if (name != NULL) {
	const TypeParam *prm = TclTypeFindParam(envPtr->params, name, nameLen);
	Tcl_Size i;

	for (i = 0; i < nameLen && TclTypeIsNameChar(name[i]); i++) {
	    /* vide */
	}
	if (nameLen == 0 || i != nameLen || prm == NULL) {
	    ERR(interp, "ARITY", "bad list size \"%.*s\": expected a number "
		    "of elements or an int parameter such as $n",
		    (int) (end - p), p);
	    return TCL_ERROR;
	}
	if (prm->isType || prm->type->kind != TCLT_INT) {
	    ERR(interp, "ARITY", "parameter \"%s\" cannot give a list size: "
		    "it is not an int", Tcl_GetString(prm->name));
	    return TCL_ERROR;
	}
	text = Tcl_GetString(prm->value);
	if (ParseNatural(text, (Tcl_Size) strlen(text), arityPtr) != TCL_OK) {
	    ERR(interp, "ARITY", "bad list size %s (from parameter \"%s\"): "
		    "a size cannot be negative", text,
		    Tcl_GetString(prm->name));
	    return TCL_ERROR;
	}
	return TCL_OK;
    }
    if (ParseNatural(p, end - p, arityPtr) != TCL_OK) {
	if (TclTypeFindParam(envPtr->params, p, end - p) != NULL) {
	    ERR(interp, "ARITY", "bad list size \"%.*s\": to use the "
		    "parameter, write list($%.*s)", (int) (end - p), p,
		    (int) (end - p), p);
	    return TCL_ERROR;
	}
	/* un préfixe : list(int(u,16,be)).T */
	{
	    Tcl_WideInt n;
	    int z;

	    return TclTypesParseSize(interp, envPtr->d, "list", p, end - p, 0,
		    NULL, &n, &z, dynPtr);
	}
    }
    return TCL_OK;
}

/*
 * v17g : list(LO:HI), le nombre d'éléments dans un intervalle, noté comme
 * les intervalles des chemins ($L(1:3)) : LO un naturel, HI un naturel ou
 * Inf. Un « : » seul (« :: » appartient à un nom d'espace :
 * list(::ns::u16).T). TCL_CONTINUE : pas un intervalle.
 */
static int
ParseListRange(Tcl_Interp *interp, const char *text, Tcl_Size len,
	Tcl_Size *loPtr, Tcl_Size *hiPtr)
{
    const char *p = SkipSpace(text, text + len), *end = text + len, *colon;
    const char *q;

    while (end > p && isspace(UCHAR(end[-1]))) {
	end--;
    }
    for (colon = NULL, q = p; q < end; q++) {
	if (*q == ':') {
	    if (q + 1 < end && q[1] == ':') {
		return TCL_CONTINUE;	/* un nom qualifié */
	    }
	    if (colon != NULL) {
		return TCL_CONTINUE;
	    }
	    colon = q;
	}
    }
    if (colon == NULL) {
	return TCL_CONTINUE;
    }
    {
	const char *lo = p, *loEnd = colon, *hi = colon + 1, *hiEnd = end;

	while (loEnd > lo && isspace(UCHAR(loEnd[-1]))) {
	    loEnd--;
	}
	hi = SkipSpace(hi, hiEnd);
	if (lo == loEnd || ParseNatural(lo, loEnd - lo, loPtr) != TCL_OK) {
	    ERR(interp, "ARITY", "bad list size \"%.*s\": the lower bound of "
		    "a range is a number of elements, as in list(1:Inf)",
		    (int) (end - p), p);
	    return TCL_ERROR;
	}
	if (hiEnd - hi == 3 && strncmp(hi, "Inf", 3) == 0) {
	    *hiPtr = -1;
	} else if (hi == hiEnd || ParseNatural(hi, hiEnd - hi, hiPtr)
		!= TCL_OK) {
	    ERR(interp, "ARITY", "bad list size \"%.*s\": the upper bound of "
		    "a range is a number of elements or Inf, as in list(1:Inf)%s",
		    (int) (end - p), p, (hiEnd - hi >= 3
			&& strncmp(hi, "end", 3) == 0)
		    ? " (end names the last element of a list that exists)" : "");
	    return TCL_ERROR;
	} else if (*hiPtr < *loPtr) {
	    ERR(interp, "ARITY", "bad list size \"%.*s\": the upper bound is "
		    "below the lower one", (int) (end - p), p);
	    return TCL_ERROR;
	}
    }
    return TCL_OK;
}

/*
 * v17i : le type de la partie CHEMIN de tp (« a.b.c », chaque pas un champ,
 * un indice, une clé ou une variante). NULL et un message sinon.
 */
static TclType *
TypePathOf(Tcl_Interp *interp, TclType *tp, const char *a, Tcl_Size alen,
	const char *w, Tcl_Size wlen)
{
    const char *p = a, *end = a + alen, *q;
    Tcl_Size i;

    while (p < end && isspace(UCHAR(*p))) {
	p++;
    }
    while (end > p && isspace(UCHAR(end[-1]))) {
	end--;
    }
    if (p == end) {
	ERR(interp, "PATH", "%.*s(): a type path names a part, as in "
		"%.*s(field)", (int) wlen, w, (int) wlen, w);
	return NULL;
    }
    while (p < end) {
	Tcl_Size sl;

	for (q = p; q < end && *q != '.'; q++) {
	}
	sl = q - p;
	if (sl == 0) {
	    ERR(interp, "PATH", "bad type path \"%.*s\"", (int) alen, a);
	    return NULL;
	}
	while (tp->under != NULL && tp->kind != TCLT_PRODUCT
		&& tp->kind != TCLT_LIST && tp->kind != TCLT_DICT
		&& tp->kind != TCLT_SUM) {
	    tp = tp->under;
	}
	switch (tp->kind) {
	case TCLT_PRODUCT:
	case TCLT_SUM:
	    for (i = 0; i < tp->nfields; i++) {
		const char *fn = (tp->fields[i].name != NULL)
			? Tcl_GetString(tp->fields[i].name) : "";

		if ((Tcl_Size) strlen(fn) == sl && memcmp(fn, p, sl) == 0) {
		    break;
		}
	    }
	    if (i == tp->nfields || tp->fields[i].type == NULL) {
		ERR(interp, "PATH", "%s has no %s \"%.*s\"", tp->name,
			tp->kind == TCLT_SUM ? "variant with a value" : "field",
			(int) sl, p);
		return NULL;
	    }
	    tp = tp->fields[i].type;
	    break;
	case TCLT_LIST:
	    {
		Tcl_Size n;

		if (!(sl == 1 && *p == '*') && !(sl == 3
			&& memcmp(p, "end", 3) == 0)
			&& ParseNatural(p, sl, &n) != TCL_OK) {
		    ERR(interp, "PATH", "%s is a list: a type path names an "
			    "element by an index, end or *, not \"%.*s\"",
			    tp->name, (int) sl, p);
		    return NULL;
		}
		if (tp->elem == NULL) {
		    ERR(interp, "PATH", "%s has untyped elements", tp->name);
		    return NULL;
		}
		tp = tp->elem;
	    }
	    break;
	case TCLT_DICT:
	    if (tp->keyed) {
		for (i = 0; i < tp->nkeys; i++) {
		    const char *kn = Tcl_GetString(tp->keys[i].name);

		    if ((Tcl_Size) strlen(kn) == sl && memcmp(kn, p, sl) == 0) {
			break;
		    }
		}
		if (i == tp->nkeys) {
		    ERR(interp, "PATH", "%s has no key \"%.*s\"", tp->name,
			    (int) sl, p);
		    return NULL;
		}
	    }
	    if (tp->elem == NULL) {
		ERR(interp, "PATH", "%s has untyped values", tp->name);
		return NULL;
	    }
	    tp = tp->elem;
	    break;
	default:
	    ERR(interp, "PATH", "%s has no parts: \"%.*s\" goes too far",
		    tp->name, (int) (end - p), p);
	    return NULL;
	}
	p = (q < end) ? q + 1 : q;
    }
    return tp;
}

/* var(typed) : la variable visée doit être typée. */

static int
ParseVarArgs(Tcl_Interp *interp, const char *text, Tcl_Size len,
	Tcl_Size *typedPtr)
{
    const char *p = SkipSpace(text, text + len), *end = text + len;

    while (end > p && isspace(UCHAR(end[-1]))) {
	end--;
    }
    if (end - p == 5 && memcmp(p, "typed", 5) == 0) {
	*typedPtr = 1;
	return TCL_OK;
    }
    ERR(interp, "ARITY", "bad argument \"%.*s\" for var: the only option is "
	    "var(typed)", (int) (end - p), p);
    return TCL_ERROR;
}

static void
FreeKeyArray(TclDictKey *keys, Tcl_Size n, TclDictKey *partial)
{
    if (partial != NULL) {
	if (partial->name != NULL) {
	    Tcl_DecrRefCount(partial->name);
	}
	if (partial->defcmd != NULL) {
	    Tcl_DecrRefCount(partial->defcmd);
	}
	if (partial->defval != NULL) {
	    Tcl_DecrRefCount(partial->defval);
	}
    }
    if (keys != NULL) {
	TclTypesFreeKeys(keys, n);
    }
}

/*
 * Une clé ou une valeur : "entre guillemets", {entre accolades}, $param ou
 * un mot nu. Pour la clé, un mot nu est un nom (lettres, chiffres, _). Pour
 * la valeur, c'est tout jusqu'à la virgule. "$param" (seulement dans le
 * corps d'un type paramétré) vaut la valeur de l'argument.
 */

int
TclTypeParseWord(Tcl_Interp *interp, const TypeEnv *envPtr, const char **pp,
	const char *end, int isValue, Tcl_Obj **objPtr)
{
    const char *p = *pp, *q;
    Tcl_Size scanned;
    Tcl_Obj *msg = NULL;
    const char *code = NULL;

    if (p < end && (*p == '"' || *p == '{')) {
	if (ParseQuotedOrBraced(interp, p, end - p, (*p == '"') ? QUOTED
		: BRACED, objPtr, &scanned, &msg, &code) != TCL_OK) {
	    if (interp != NULL) {
		Tcl_SetObjResult(interp, msg);
	    } else {
		TclDiscard(msg);
	    }
	    return TCL_ERROR;
	}
	*pp = p + scanned;
	return TCL_OK;
    }
    if (p < end && *p == '$' && envPtr != NULL && envPtr->params != NULL
	    && envPtr->params->n > 0) {
	const TypeParam *prm;

	for (q = p + 1; q < end && TclTypeIsNameChar(*q); q++) {
	    /* vide */
	}
	prm = TclTypeFindParam(envPtr->params, p + 1, q - p - 1);
	if (prm == NULL) {
	    ERR(interp, "PARAM", "unknown parameter \"%.*s\" (write {%.*s} "
		    "for a literal text)", (int) (q - p), p, (int) (q - p), p);
	    return TCL_ERROR;
	}
	if (prm->isType) {
	    ERR(interp, "PARAM", "parameter \"%s\" is a type: it cannot be "
		    "used as a value", Tcl_GetString(prm->name));
	    return TCL_ERROR;
	}
	if (isValue) {
	    const char *r = SkipSpace(q, end);

	    if (r < end && *r != ',') {
		ERR(interp, "PARAM", "unexpected text after \"%.*s\"",
			(int) (q - p), p);
		return TCL_ERROR;
	    }
	}
	*pp = q;
	*objPtr = Tcl_NewStringObj(Tcl_GetString(prm->value),
		TCL_AUTO_LENGTH);
	return TCL_OK;
    }
    q = p;
    if (isValue) {
	while (q < end && *q != ',') {
	    q++;
	}
	*pp = q;
	while (q > p && isspace(UCHAR(q[-1]))) {
	    q--;
	}
    } else {
	while (q < end && TclTypeIsNameChar(*q)) {
	    q++;
	}
	*pp = q;
    }
    *objPtr = Tcl_NewStringObj(p, q - p);
    return TCL_OK;
}

/*
 * dict(x, y, z?, w?=0, "a b") : une liste d'éléments séparés par des
 * virgules. Chaque élément est une clé, puis éventuellement "?" (elle peut
 * manquer), puis éventuellement "=" et une valeur par défaut (qui exige
 * "?"). Un élément vide est la clé vide : dict() n'admet que "".
 */

static int
ParseDictKeys(Tcl_Interp *interp, const TypeEnv *envPtr, const char *text,
	Tcl_Size len, TclDictKey **keysPtr, Tcl_Size *nPtr)
{
    const char *p = text, *end = text + len;
    TclDictKey *keys = NULL, k;
    Tcl_Size n = 0, cap = 0, i;

    while (1) {
	memset(&k, 0, sizeof(k));
	p = SkipSpace(p, end);
	if (TclTypeParseWord(interp, envPtr, &p, end, 0, &k.name) != TCL_OK) {
	    goto fail;
	}
	Tcl_IncrRefCount(k.name);
	p = SkipSpace(p, end);
	if (p < end && *p == '?') {
	    k.optional = 1;
	    p = SkipSpace(p + 1, end);
	}
	if (p < end && *p == '=') {
	    if (!k.optional) {
		ERR(interp, "ARITY", "key \"%s\" has a default value but is "
			"not optional: write %s?=value", Tcl_GetString(k.name),
			Tcl_GetString(k.name));
		goto fail;
	    }
	    p = SkipSpace(p + 1, end);
	    if (p < end && (*p == '[' || IsVariableStart(p, end - p))) {
		/* défaut calculé : [script] ou $nom (cf. VariableDefault) */

		Tcl_Obj *word = NULL, *msg = NULL, *dv = NULL, *dc = NULL;
		const char *code = NULL;
		Tcl_Size used = 0;
		int ok;

		if (*p == '[') {
		    ok = ParseScriptWord(p, end - p, &dc, &used, &msg, &code);
		} else {
		    ok = ParseVariableWord(p, end - p, &word, &used, &msg, &code);
		    if (ok == TCL_OK) {
			Tcl_IncrRefCount(word);
			ok = VariableDefault(interp, envPtr, word, &dv, &dc);
			Tcl_DecrRefCount(word);
		    }
		}
		if (ok != TCL_OK) {
		    if (msg != NULL) {
			if (interp != NULL) {
			    Tcl_SetObjResult(interp, msg);
			} else {
			    TclDiscard(msg);
			}
		    }
		    goto fail;
		}
		p += used;
		if (dv != NULL) {
		    k.defval = dv;
		    Tcl_IncrRefCount(k.defval);
		} else {
		    k.defcmd = dc;
		    Tcl_IncrRefCount(k.defcmd);
		}
	    } else {
		if (TclTypeParseWord(interp, envPtr, &p, end, 1, &k.defval)
			!= TCL_OK) {
		    goto fail;
		}
		Tcl_IncrRefCount(k.defval);
	    }
	    p = SkipSpace(p, end);
	}
	if (p < end && *p != ',') {
	    ERR(interp, "ARITY", "unexpected text \"%.*s\" in the key list of "
		    "dict(...)", (int) (end - p), p);
	    goto fail;
	}
	for (i = 0; i < n; i++) {
	    if (strcmp(Tcl_GetString(keys[i].name),
		    Tcl_GetString(k.name)) == 0) {
		ERR(interp, "ARITY", "duplicate key \"%s\" in dict(...)",
			Tcl_GetString(k.name));
		goto fail;
	    }
	}
	if (n == cap) {
	    cap = cap ? 2 * cap : 4;
	    keys = (TclDictKey *) Tcl_Realloc(keys, cap * sizeof(TclDictKey));
	}
	keys[n++] = k;
	memset(&k, 0, sizeof(k));
	if (p >= end) {
	    break;
	}
	p++;				/* la virgule */
    }
    *keysPtr = keys;
    *nPtr = n;
    return TCL_OK;

  fail:
    FreeKeyArray(keys, n, &k);
    return TCL_ERROR;
}

/*
 * ParseOrigin --
 *
 *	ORIGINE d'un lien. Formes : "//" et "file://" (les données de l'appel),
 *	"//NOM/" et "file://NOM/" (le référentiel enregistré sous NOM),
 *	"memory://NOM/" (une zone mémoire enregistrée sous NOM), "./", "../"
 *	("../../"...) et ".". Les formes "file" sont ramenées à "//" et "//NOM/".
 */

static int
IsSpaceNameChar(int c)
{
    return isalnum(UCHAR(c)) || c == '_' || c == '-' || c == '.' || c == ':';
}

static int
ParseOrigin(
    Tcl_Interp *interp,
    TypeData *d,
    const char *a,
    Tcl_Size alen,
    const char *s,
    Tcl_Size len,
    TclBinLink *lk)
{
    Tcl_Size k;
    const char *rest = NULL;
    Tcl_Size rl = 0;
    int memory = 0;
    Tcl_DString ds;

    if (len >= 7 && memcmp(s, "file://", 7) == 0) {
	rest = s + 7;
	rl = len - 7;
    } else if (len >= 9 && memcmp(s, "memory://", 9) == 0) {
	rest = s + 9;
	rl = len - 9;
	memory = 1;
    } else if (len >= 2 && memcmp(s, "//", 2) == 0) {
	rest = s + 2;
	rl = len - 2;
    }
    if (rest != NULL) {
	if (rl == 0) {
	    if (memory) {
		ERR(interp, "ARITY", "*(%.*s): memory:// needs the name of a "
			"registered space, as in memory://proc1/", (int) alen, a);
		return TCL_ERROR;
	    }
	    lk->origin = TclTypesKeepText(d, "//", 2);
	    return TCL_OK;
	}
	if (rl < 2 || rest[rl - 1] != '/') {
	    ERR(interp, "ARITY", "*(%.*s): a space is written //name/ (the "
		    "final / is required), not \"%.*s\"", (int) alen, a,
		    (int) len, s);
	    return TCL_ERROR;
	}
	for (k = 0; k < rl - 1; k++) {
	    if (!IsSpaceNameChar(rest[k])) {
		ERR(interp, "ARITY", "*(%.*s): the space name may use letters, "
			"digits and _ - . : only", (int) alen, a);
		return TCL_ERROR;
	    }
	}
	Tcl_DStringInit(&ds);
	Tcl_DStringAppend(&ds, memory ? "memory://" : "//", memory ? 9 : 2);
	Tcl_DStringAppend(&ds, rest, rl);
	lk->origin = TclTypesKeepText(d, Tcl_DStringValue(&ds),
		Tcl_DStringLength(&ds));
	Tcl_DStringFree(&ds);
	return TCL_OK;
    }
    if (!((len == 2 && memcmp(s, "./", 2) == 0) || (len == 1 && s[0] == '.'))) {
	/* ../ ou ../../ ... */

	int ok = (len >= 3 && len % 3 == 0);

	for (k = 0; ok && k < len; k += 3) {
	    if (memcmp(s + k, "../", 3) != 0) {
		ok = 0;
	    }
	}
	if (!ok) {
	    ERR(interp, "ARITY", "*(%.*s): the origin must be //, //name/, "
		    "file://, memory://name/, ./, ../ (or ../../...) or . (the "
		    "field), not \"%.*s\"", (int) alen, a, (int) len, s);
	    return TCL_ERROR;
	}
    }
    lk->origin = TclTypesKeepText(d, s, len);
    return TCL_OK;
}

/*
 * ParseLinkArgs --
 *
 *	Grammaire propre à *(...) :   ORIGINE , REPR ?, option ...?
 *	ORIGINE : "//" ou "file://" (début des données), "//NOM/",
 *	"memory://NOM/" (un référentiel enregistré), "./" (début de la
 *	structure englobante), "../" (et "../../"...), "." (le champ lui-même).
 *	REPR    : un type entier (u32le, int(s,32,le)...).
 *	option  : null  |  null=VALEUR   (0 si omise)
 */

static int
ParseLinkArgs(
    Tcl_Interp *interp,
    TypeEnv *envPtr,
    const char *a,
    Tcl_Size alen,
    TclBinLink **linkPtr)
{
    TypeData *d = envPtr->d;
    const char *p = a, *end = a + alen;
    Tcl_Size index = 0;
    TclBinLink *lk = (TclBinLink *) TclTypesKeep(d, Tcl_Alloc(sizeof(*lk)));

    memset(lk, 0, sizeof(*lk));
    while (p <= end) {
	const char *q = p, *s, *e;
	int depth = 0;
	Tcl_Size len;

	while (q < end && !(depth == 0 && *q == ',')) {
	    if (*q == '(') {
		depth++;
	    } else if (*q == ')') {
		depth--;
	    }
	    q++;
	}
	s = p;
	e = q;
	while (s < e && isspace(UCHAR(*s))) {
	    s++;
	}
	while (e > s && isspace(UCHAR(e[-1]))) {
	    e--;
	}
	len = e - s;
	if (len == 0) {
	    ERR(interp, "ARITY", "*(%.*s): empty argument", (int) alen, a);
	    return TCL_ERROR;
	}
	if (index == 0) {
	    if (ParseOrigin(interp, d, a, alen, s, len, lk) != TCL_OK) {
		return TCL_ERROR;
	    }
	} else if (index == 1) {
	    TclType *rt;
	    const char *par = (const char *) memchr(s, '(', len);

	    if (par != NULL && par > s && s[len - 1] == ')'
		    && ((par - s == 3 && memcmp(s, "int", 3) == 0)
		    || (par - s == 6 && memcmp(s, "double", 6) == 0))) {
		/* int(u,32,le) en toutes lettres */

		rt = TclTypesBinaryType(interp, d, s, par - s, par + 1,
			len - (par - s) - 2, envPtr->params);
	    } else {
		rt = TclTypesResolve(interp, d, envPtr->selfName,
			envPtr->self, s, len);
	    }
	    if (rt == NULL) {
		return TCL_ERROR;
	    }
	    if (rt->kind != TCLT_INT || (rt->binKind != TCLBIN_UINT
		    && rt->binKind != TCLBIN_SINT)) {
		ERR(interp, "ARITY", "*(...): the address is stored in an "
			"integer type with a binary form (u32le, "
			"int(s,32,le)...), not \"%.*s\"", (int) len, s);
		return TCL_ERROR;
	    }
	    lk->repr = rt;
	} else if (len == 4 && memcmp(s, "null", 4) == 0) {
	    lk->nullVal = TclTypesKeepText(d, "0", 1);
	} else if (len > 5 && memcmp(s, "null=", 5) == 0) {
	    Tcl_Size k;
	    char *endp;

	    (void) strtoll(s + 5, &endp, 0);
	    for (k = 5; k < len; k++) {
		if (s[k] == ' ') {
		    break;
		}
	    }
	    if (endp != e) {
		ERR(interp, "ARITY", "*(...): null= needs an integer, not "
			"\"%.*s\"", (int) (len - 5), s + 5);
		return TCL_ERROR;
	    }
	    lk->nullVal = TclTypesKeepText(d, s + 5, len - 5);
	} else if (len == 6 && memcmp(s, "opaque", 6) == 0) {
	    ERR(interp, "ARITY", "*(...): the opaque option is not "
		    "implemented yet");
	    return TCL_ERROR;
	} else {
	    ERR(interp, "ARITY", "*(...): unknown option \"%.*s\" (null, "
		    "null=VALUE)", (int) len, s);
	    return TCL_ERROR;
	}
	index++;
	if (q >= end) {
	    break;
	}
	p = q + 1;
    }
    if (index < 2) {
	ERR(interp, "ARITY", "*(%.*s): write *(origin,repr).T, as in "
		"*(//,u32le).pe", (int) alen, a);
	return TCL_ERROR;
    }
    *linkPtr = lk;
    return TCL_OK;
}

/*
 * Construit le type d'une collection à partir de son constructeur
 * (list(...) ou dict(...)) et du type de ses éléments. Les valeurs par
 * défaut sont validées ICI, contre le type des valeurs du dictionnaire : un
 * défaut invalide est une erreur de définition. Prend les clés du
 * constructeur.
 */

static int
MakeCtorType(Tcl_Interp *interp, TypeEnv *envPtr, TypeItem *ctor,
	TclType *elem, TclType **tpPtr)
{
    TypeData *d = envPtr->d;
    Tcl_Size i;

    if (ctor->type == d->tAt) {
	*tpPtr = TclTypesMakeAt(d, elem, ctor->atExpr);
	return TCL_OK;
    }
    if (ctor->type == d->tLink) {
	*tpPtr = TclTypesMakeLink(interp, d, elem, ctor->link);
	return (*tpPtr != NULL) ? TCL_OK : TCL_ERROR;
    }
    if (ctor->type == d->tList) {
	if (ctor->dyn != NULL) {
	    *tpPtr = TclTypesMakeListDyn(d, elem, ctor->dyn);
	} else {
	    *tpPtr = ctor->lenRange ? TclTypesMakeListRange(d, elem,
		    ctor->lenMin, ctor->lenMax)
		    : TclTypesMakeListN(d, elem, ctor->arity);
	}
	return TCL_OK;
    }
    if (ctor->type == d->tVar) {
	*tpPtr = TclTypesMakeVar(d, elem, ctor->arity == 1);
	return TCL_OK;
    }
    for (i = 0; i < ctor->nd; i++) {
	TclDictKey *k = &ctor->dkeys[i];

	/* Le type en cours de définition n'est pas encore complet. */

	if (k->defval != NULL && elem != envPtr->self
		&& TclTypeValidate(NULL, elem, k->defval, -1, NULL)
		!= TCL_OK) {
	    ERR(interp, "ARITY", "the default value \"%s\" of key \"%s\" is "
		    "not a valid %s", Tcl_GetString(k->defval),
		    Tcl_GetString(k->name), elem->name);
	    return TCL_ERROR;
	}
    }
    *tpPtr = TclTypesMakeDict(d, elem, 1, ctor->dkeys, ctor->nd);
    ctor->dkeys = NULL;			/* possession transmise */
    ctor->nd = 0;
    return TCL_OK;
}

/*
 * v17u : le dernier argument de T(a, b, (expr)) est-il un prédicat, une
 * expression entre parenthèses ? *restLen : la longueur des arguments qui
 * le précèdent (sans la virgule), [*pp, *pe) : le prédicat, parenthèses
 * comprises.
 */
static int
SplitPredicate(const char *a, Tcl_Size alen, Tcl_Size *restLen,
	const char **pp, const char **pe)
{
    const char *p = a, *end = a + alen, *lastComma = NULL, *s, *e;
    int par = 0, br = 0, bk = 0, dq = 0;

    for (; p < end; p++) {
	char c = *p;

	if (c == '\\') {
	    p++;
	    continue;
	}
	if (dq) {
	    if (c == '"') {
		dq = 0;
	    }
	    continue;
	}
	switch (c) {
	case '"': dq = 1; break;
	case '(': par++; break;
	case ')': par--; break;
	case '{': br++; break;
	case '}': br--; break;
	case '[': bk++; break;
	case ']': bk--; break;
	case ',':
	    if (par == 0 && br == 0 && bk == 0) {
		lastComma = p;
	    }
	    break;
	}
    }
    s = lastComma ? lastComma + 1 : a;
    e = end;
    while (s < e && isspace(UCHAR(*s))) {
	s++;
    }
    while (e > s && isspace(UCHAR(e[-1]))) {
	e--;
    }
    if (e - s < 2 || *s != '(' || e[-1] != ')') {
	return 0;
    }
    /* la parenthèse ouvrante se ferme-t-elle au dernier caractère ? */
    par = 0;
    dq = 0;
    for (p = s; p < e; p++) {
	if (*p == '\\') {
	    p++;
	    continue;
	}
	if (dq) {
	    if (*p == '"') {
		dq = 0;
	    }
	    continue;
	}
	if (*p == '"') {
	    dq = 1;
	} else if (*p == '(') {
	    par++;
	} else if (*p == ')' && --par == 0 && p != e - 1) {
	    return 0;
	}
    }
    *pp = s;
    *pe = e;
    if (lastComma == NULL) {
	*restLen = 0;
    } else {
	const char *r = lastComma;

	while (r > a && isspace(UCHAR(r[-1]))) {
	    r--;
	}
	*restLen = r - a;
    }
    return 1;
}

/* list(2) ou dict(x, y) SANS "." : les éléments sont des chaînes. */

static int
ResolveCtor(Tcl_Interp *interp, TypeEnv *envPtr, TypeItem *it)
{
    TclType *tp;

    if (it->kind != SK_CTOR) {
	return TCL_OK;
    }
    if (it->type == envPtr->d->tAt) {
	ERR(interp, "NEST", "at(...) needs the type of the value: write "
		"at(%s).T", it->atExpr);
	return TCL_ERROR;
    }
    if (it->type == envPtr->d->tLink) {
	ERR(interp, "NEST", "*(...) needs the type of the target: write "
		"*(%s,...).T", it->link->origin);
	return TCL_ERROR;
    }
    if (MakeCtorType(interp, envPtr, it, envPtr->d->tString, &tp) != TCL_OK) {
	return TCL_ERROR;
    }
    ReleaseItem(it);
    it->kind = SK_TYPE;
    it->type = tp;
    return TCL_OK;
}

/*
 * Transforme un élément en type. Un composite est figé (interné, ou versé
 * dans into pour la racine d'un "type def") ; une valeur seule est une
 * énumération à un littéral ; un champ seul est un produit à un champ.
 */

static int
FinishItem(Tcl_Interp *interp, TypeEnv *envPtr, TypeItem *it, TclType *into,
	TclType **tpPtr)
{
    TypeItem comp;

    if (ResolveCtor(interp, envPtr, it) != TCL_OK) {
	return TCL_ERROR;
    }
    switch (it->kind) {
    case SK_TYPE:
	*tpPtr = it->type;
	return TCL_OK;
    case SK_COMP:
	*tpPtr = TclTypesFinishSum(interp, envPtr->d, envPtr->selfName,
		it->comp, it->fields, it->n, into, it->isUnion);
	it->fields = NULL;		/* possession transmise */
	it->n = it->cap = 0;
	return (*tpPtr != NULL) ? TCL_OK : TCL_ERROR;
    case SK_VALUE:
	memset(&comp, 0, sizeof(comp));
	comp.kind = SK_COMP;
	comp.comp = TCLT_SUM;
	break;
    case SK_FIELD:
	memset(&comp, 0, sizeof(comp));
	comp.kind = SK_COMP;
	comp.comp = TCLT_PRODUCT;
	break;
    default:
	ERR(interp, "SYNTAX", "invalid type expression");
	return TCL_ERROR;
    }
    if (AddElement(interp, &comp, it) != TCL_OK) {
	ReleaseItem(&comp);
	return TCL_ERROR;
    }
    *tpPtr = TclTypesFinish(interp, envPtr->d, envPtr->selfName, comp.comp,
	    comp.fields, comp.n, into);
    return (*tpPtr != NULL) ? TCL_OK : TCL_ERROR;
}

/* --------------------------------------------------------------------
 * Les opérations de construction (table builder[])
 * -------------------------------------------------------------------- */

/* "}" : groupement simple {X}, ou champ nommé {X}nom. */

static int
BuildGroup(Tcl_Interp *interp, TypeEnv *envPtr)
{
    TypeItem name = PopItem(envPtr);
    TypeItem *x = ITEMS(envPtr) + envPtr->nStack - 1;
    TclType *tp;
    int rc = TCL_ERROR;

    if (ResolveCtor(interp, envPtr, x) != TCL_OK) {
	goto done;
    }
    if (name.obj == NULL) {
	/* Groupement : l'élément traverse. Un composite est figé, pour
	 * qu'un parent ne le fusionne pas avec ses propres éléments. */

	if (x->kind == SK_COMP) {
	    if (FinishItem(interp, envPtr, x, NULL, &tp) != TCL_OK) {
		goto done;
	    }
	    ReleaseItem(x);
	    x->kind = SK_TYPE;
	    x->type = tp;
	}
	rc = TCL_OK;
	goto done;
    }

    /* v16w : {{double}r}cercle, un champ seul nommé : un produit à un
     * champ (comme type def C {{double}r}) */
    /* 13 décembre : {"n"}nom, un champ de type constant (le type anonyme
     * dont la seule valeur est n), comme "n" dans une somme */
    if ((x->kind != SK_TYPE) && (x->kind != SK_COMP)
	    && (x->kind != SK_FIELD) && (x->kind != SK_VALUE)) {
	ERR(interp, "SYNTAX", "\"%s\" can only name a type, not a "
		"value", Tcl_GetString(name.obj));
	goto done;
    }
    if (FinishItem(interp, envPtr, x, NULL, &tp) != TCL_OK) {
	goto done;
    }
    ReleaseItem(x);
    x->kind = SK_FIELD;
    x->type = tp;
    SetRef(&x->obj, name.obj);
    rc = TCL_OK;

  done:
    ReleaseItem(&name);
    return rc;
}


/* "," et ";" : accumulent dans un composite ; le chaînage est à gauche. */

static int
BuildSeparated(Tcl_Interp *interp, TypeEnv *envPtr, TclTypeKind kind,
	int isUnion)
{
    TypeItem r = PopItem(envPtr);
    TypeItem l = PopItem(envPtr);
    TypeItem comp;
    int rc = TCL_ERROR;

    memset(&comp, 0, sizeof(comp));
    if (ResolveCtor(interp, envPtr, &l) != TCL_OK
	    || ResolveCtor(interp, envPtr, &r) != TCL_OK) {
	goto done;
    }
    /*
     * ";" et "," au même niveau : ni un produit dont un champ serait une
     * somme sans nom, ni une somme dont une variante serait un produit sans
     * accolades. On regroupe et on nomme la partie intérieure.
     */
    if ((l.kind == SK_COMP && l.comp != kind)
	    || (r.kind == SK_COMP && r.comp != kind)) {
	ERR(interp, "SYNTAX", "mixing \";\" and \",\" at the same level: group "
		"and name the inner part, as {int}a; {{int}b, {string}c}u, or "
		"define it with type def");
	goto done;
    }
    if (kind == TCLT_SUM && ((l.kind == SK_COMP && l.isUnion != isUnion)
	    || (r.kind == SK_COMP && r.isUnion != isUnion))) {
	ERR(interp, "SYNTAX", "mixing \",\" and \"|\" at the same level: a "
		"sum (,) tags its variants, a union (|) does not; group the "
		"inner part");
	goto done;
    }
    /* Dans un produit, tout champ a un nom, un groupe aussi : {...}nom. */
    if (kind == TCLT_PRODUCT
	    && ((l.kind == SK_TYPE && l.type->kind == TCLT_SUM)
		|| (r.kind == SK_TYPE && r.type->kind == TCLT_SUM))) {
	ERR(interp, "SYNTAX", "a product field must be written {type}name: "
		"a group needs its name after the closing brace, as "
		"{int}a; {{int}b, {string}c}u");
	goto done;
    }
    if (l.kind == SK_COMP) {
	comp = l;			/* on poursuit l'accumulation */
	memset(&l, 0, sizeof(l));
    } else {
	memset(&comp, 0, sizeof(comp));
	comp.kind = SK_COMP;
	comp.comp = kind;
	comp.isUnion = isUnion;
	if (AddElement(interp, &comp, &l) != TCL_OK) {
	    goto done;
	}
    }
    if (AddElement(interp, &comp, &r) != TCL_OK) {
	goto done;
    }
    *PushItem(envPtr, SK_COMP) = comp;
    memset(&comp, 0, sizeof(comp));
    rc = TCL_OK;

  done:
    ReleaseItem(&comp);
    ReleaseItem(&l);
    ReleaseItem(&r);
    return rc;
}

/*
 * "." : list.T, dict.T, list(2).T, dict(x, y).T. Le constructeur est le
 * type list ou dict, nu ou avec ses arguments (SK_CTOR).
 */

static int
BuildNest(Tcl_Interp *interp, TypeEnv *envPtr)
{
    TypeItem r = PopItem(envPtr);
    TypeItem l = PopItem(envPtr);
    TypeData *d = envPtr->d;
    TclType *tp;
    int rc = TCL_ERROR;

    if (ResolveCtor(interp, envPtr, &r) != TCL_OK) {
	goto done;
    }
    if (r.kind != SK_TYPE) {
	ERR(interp, "NEST", "the right operand of \".\" must be a type");
	goto done;
    }
    if (l.kind == SK_CTOR) {
	if (MakeCtorType(interp, envPtr, &l, r.type, &tp) != TCL_OK) {
	    goto done;
	}
    } else if ((l.kind == SK_TYPE) && (l.type == d->tList)) {
	tp = TclTypesMakeListExplicit(d, r.type);
    } else if ((l.kind == SK_TYPE) && (l.type == d->tDict)) {
	tp = TclTypesMakeDict(d, r.type, 0, NULL, 0);
    } else if ((l.kind == SK_TYPE) && (l.type == d->tVar)) {
	tp = TclTypesMakeVar(d, r.type, 0);
    } else {
	ERR(interp, "NEST", "only list, dict and var can be nested "
		"with \".\"");
	goto done;
    }
    PushItem(envPtr, SK_TYPE)->type = tp;
    rc = TCL_OK;

  done:
    ReleaseItem(&l);
    ReleaseItem(&r);
    return rc;
}

/*
 * VariableDefault --
 *
 *	Le jeton $nom d'un défaut. Dans le corps d'un type paramétré, $nom
 *	est d'abord un PARAMÈTRE, résolu à l'instanciation :
 *	  - {int}n, {string}s ... : sa valeur devient le défaut (littéral) ;
 *	  - {cmd}c : sa commande devient le script du défaut, évalué à chaque
 *	    construction ;
 *	  - {type}T : erreur.
 *	Sinon (nom qualifié, ${nom}, a(i), ou type non paramétré) c'est une
 *	variable lue au niveau global à chaque construction, comme [set nom].
 *	Rend un défaut littéral dans *defvalPtr OU un script dans *defcmdPtr
 *	(objets neufs, refcount 0).
 */

static int
VariableDefault(Tcl_Interp *interp, const TypeEnv *envPtr, Tcl_Obj *ref,
	Tcl_Obj **defvalPtr, Tcl_Obj **defcmdPtr)
{
    const char *text = Tcl_GetString(ref);
    Tcl_Parse parse;
    const TypeParam *prm = NULL;
    int simple = 0, generic;
    char *name = NULL;
    Tcl_Obj *words[4];

    *defvalPtr = *defcmdPtr = NULL;
    if (Tcl_ParseVarName(NULL, text, strlen(text), &parse, 0) != TCL_OK
	    || parse.numTokens < 2) {
	Tcl_FreeParse(&parse);
	ERR(interp, "VARIABLE", "invalid variable reference \"%s\"", text);
	return TCL_ERROR;
    }
    if (parse.tokenPtr[0].numComponents == 1 && text[1] != '{') {
	simple = 1;
	name = (char *) Tcl_Alloc(parse.tokenPtr[1].size + 1);
	memcpy(name, parse.tokenPtr[1].start, parse.tokenPtr[1].size);
	name[parse.tokenPtr[1].size] = '\0';
    }
    Tcl_FreeParse(&parse);
    generic = (envPtr->params != NULL && envPtr->params->n > 0);

    if (simple && generic) {
	prm = TclTypeFindParam(envPtr->params, name, (Tcl_Size) strlen(name));
	if (prm == NULL && strstr(name, "::") == NULL) {
	    ERR(interp, "PARAM", "unknown parameter \"$%s\" (to read the global "
		    "variable, write $::%s)", name, name);
	    Tcl_Free(name);
	    return TCL_ERROR;
	}
    }
    if (name != NULL) {
	Tcl_Free(name);
    }
    if (prm != NULL) {
	if (prm->isType) {
	    ERR(interp, "PARAM", "parameter \"%s\" is a type: it cannot be a "
		    "default value", Tcl_GetString(prm->name));
	    return TCL_ERROR;
	}
	if (prm->isCmd) {
	    *defcmdPtr = Tcl_NewStringObj(Tcl_GetString(prm->value),
		    TCL_AUTO_LENGTH);
	} else {
	    *defvalPtr = Tcl_NewStringObj(Tcl_GetString(prm->value),
		    TCL_AUTO_LENGTH);
	}
	return TCL_OK;
    }

    /* Variable : subst -nocommands -nobackslashes {$nom}, qui lit la variable
     * avec toute la syntaxe de Tcl (tableaux, espaces de noms). */

    words[0] = Tcl_NewStringObj("::subst", TCL_AUTO_LENGTH);
    words[1] = Tcl_NewStringObj("-nocommands", TCL_AUTO_LENGTH);
    words[2] = Tcl_NewStringObj("-nobackslashes", TCL_AUTO_LENGTH);
    words[3] = Tcl_NewStringObj(text, TCL_AUTO_LENGTH);
    *defcmdPtr = Tcl_NewListObj(4, words);
    return TCL_OK;
}

/* "=" : valeur par défaut d'un champ, validée contre le type du champ. */

static int
BuildAssign(Tcl_Interp *interp, TypeEnv *envPtr)
{
    TypeItem r = PopItem(envPtr);
    TypeItem *l = ITEMS(envPtr) + envPtr->nStack - 1;
    int rc = TCL_ERROR;

    if ((l->kind != SK_FIELD) || (r.kind != SK_VALUE)) {
	ERR(interp, "ASSIGN", "\"=\" needs a named field and a value");
	goto done;
    }
    if (r.vkind == VK_SCRIPT) {
	/* [script] : calculé à chaque construction, non validé ici */

	SetRef(&l->defcmd, r.obj);
	rc = TCL_OK;
	goto done;
    }
    if (r.vkind == VK_VARIABLE) {
	Tcl_Obj *dv, *dc;

	if (VariableDefault(interp, envPtr, r.obj, &dv, &dc) != TCL_OK) {
	    goto done;
	}
	if (dc != NULL) {
	    SetRef(&l->defcmd, dc);
	    rc = TCL_OK;
	    goto done;
	}
	Tcl_IncrRefCount(dv);
	if (TclTypeValidate(interp, l->type, dv, -1, NULL) != TCL_OK) {
	    Tcl_DecrRefCount(dv);
	    goto done;
	}
	SetRef(&l->defval, dv);
	Tcl_DecrRefCount(dv);
	rc = TCL_OK;
	goto done;
    }
    if (l->obj != NULL && Tcl_GetCharLength(l->obj) > 3 && memcmp(
	    Tcl_GetString(l->obj) + l->obj->length - 3, "...", 3) == 0) {
	/* v16y : {T}args... ?= v : v est une liste de T */
	Tcl_Size ne, k;
	Tcl_Obj **ev;

	if (Tcl_ListObjGetElements(interp, r.obj, &ne, &ev) != TCL_OK) {
	    goto done;
	}
	for (k = 0; k < ne; k++) {
	    if (TclTypeValidate(interp, l->type, ev[k], -1, NULL) != TCL_OK) {
		goto done;
	    }
	}
    } else if (TclTypeValidate(interp, l->type, r.obj, -1, NULL) != TCL_OK) {
	goto done;
    }
    SetRef(&l->defval, r.obj);
    rc = TCL_OK;

  done:
    ReleaseItem(&r);
    return rc;
}

static int
ApplyOperator(Tcl_Interp *interp, TypeEnv *envPtr, unsigned char lexeme)
{
    switch (builder[lexeme]) {
    case TB_GROUP:
	return BuildGroup(interp, envPtr);
    case TB_SUM:
	return BuildSeparated(interp, envPtr, TCLT_SUM, 0);
    case TB_UNION:
	return BuildSeparated(interp, envPtr, TCLT_SUM, 1);
    case TB_PRODUCT:
	return BuildSeparated(interp, envPtr, TCLT_PRODUCT, 0);
    case TB_NEST:
	return BuildNest(interp, envPtr);
    case TB_ASSIGN:
	return BuildAssign(interp, envPtr);
    default:
	return TCL_OK;		/* START, OPEN_BRACE : comme OPEN_PAREN */
    }
}

/* --------------------------------------------------------------------
 * TclCompileTypeTree --
 *
 *	Parcourt l'arbre SANS RÉCURSION, avec les marques, comme
 *	CompileExprTree. Les feuilles poussent un élément sur la pile ; en
 *	remontant (MARK_PARENT) chaque opérateur applique sa construction.
 *	*typeObjvPtr, *nameObjvPtr et *valueObjvPtr avancent dans les trois
 *	listes, dans l'ordre du texte.
 * -------------------------------------------------------------------- */

static int
TclCompileTypeTree(
    Tcl_Interp *interp,
    OpNode *nodes,
    Tcl_Size index,
    Tcl_Obj *const **typeObjvPtr,
    Tcl_Obj *const **nameObjvPtr,
    Tcl_Obj *const **valueObjvPtr,
    Tcl_Obj *const **argObjvPtr,
    TypeEnv *envPtr)
{
    OpNode *nodePtr = nodes + index;
    OpNode *rootPtr = nodePtr;
    const char *mp;		/* v18b : les membres /v/w d'un mot de type */
    Tcl_Size ml;
    char wbuf[256];		/* le mot sans ses membres */
    int code;

    while (1) {
	int next;

	if (nodePtr->mark == MARK_LEFT) {
	    next = nodePtr->left;
	} else if (nodePtr->mark == MARK_RIGHT) {
	    next = nodePtr->right;
	} else {
	    /* Retour au parent : on construit. */

	    if (ApplyOperator(interp, envPtr, nodePtr->lexeme) != TCL_OK) {
		return TCL_ERROR;
	    }
	    if (nodePtr == rootPtr) {
		return TCL_OK;
	    }
	    nodePtr = nodes + nodePtr->parent;
	    continue;
	}

	nodePtr->mark++;
	mp = NULL;
	ml = 0;
	switch (next) {
	case OT_EMPTY:
	    PushItem(envPtr, SK_NAME);		/* groupe sans nom */
	    break;
	case OT_TYPE: {
	    Tcl_Obj *obj = **typeObjvPtr;
	    Tcl_Size len;
	    const char *w = Tcl_GetStringFromObj(obj, &len);
	    int dollar;

	    if ((mp = (const char *) memchr(w, '/', len)) != NULL) {
		ml = len - (mp - w);	/* temp/celsius : temp, puis /celsius */
		len = mp - w;
		if (len >= (Tcl_Size) sizeof(wbuf)) {
		    ERR(interp, "SYNTAX", "type name too long");
		    return TCL_ERROR;
		}
		memcpy(wbuf, w, len);
		wbuf[len] = '\0';
		w = wbuf;
	    }
	    dollar = (len > 0 && w[0] == '$');
	    const TypeParam *prm = TclTypeFindParam(envPtr->params, w + dollar,
		    len - dollar);
	    TypeGeneric *g;
	    TclType *tp;

	    (*typeObjvPtr)++;
	    if (dollar) {
		if (prm == NULL) {
		    ERR(interp, "PARAM", "unknown parameter \"%s\"", w);
		    return TCL_ERROR;
		}
		if (!prm->isType) {
		    ERR(interp, "PARAM", "parameter \"%s\" is a value, not a "
			    "type: declare it {type}%s to use it as a type",
			    w + 1, w + 1);
		    return TCL_ERROR;
		}
		tp = prm->typeValue;
	    } else if (prm != NULL) {
		ERR(interp, "PARAM", "\"%s\" is a parameter: write $%s", w, w);
		return TCL_ERROR;
	    } else if ((g = TclTypesFindGeneric(interp, envPtr->d, w, len)) != NULL) {
		tp = TclTypesInstantiate(interp, envPtr->d, g, NULL, 0, envPtr);
	    } else {
		tp = TclTypesResolve(interp, envPtr->d, envPtr->selfName,
			envPtr->self, w, len);
	    }
	    if (tp == NULL) {
		return TCL_ERROR;
	    }
	    PushItem(envPtr, SK_TYPE)->type = tp;
	    break;
	}
	case OT_TYPEARGS: {
	    /* mot(arguments) : list et dict ont une arité ; un type
	     * paramétré reçoit ses arguments. */

	    Tcl_Obj *obj = **typeObjvPtr;
	    Tcl_Obj *aobj = **argObjvPtr;
	    Tcl_Size len, alen;
	    const char *w = Tcl_GetStringFromObj(obj, &len);
	    const char *a = Tcl_GetStringFromObj(aobj, &alen);
	    TypeGeneric *g;
	    TclType *tp;
	    TypeItem *it;

	    if ((mp = (const char *) memchr(w, '/', len)) != NULL) {
		ml = len - (mp - w);	/* opt(int)/some */
		len = mp - w;
		if (len >= (Tcl_Size) sizeof(wbuf)) {
		    ERR(interp, "SYNTAX", "type name too long");
		    return TCL_ERROR;
		}
		memcpy(wbuf, w, len);
		wbuf[len] = '\0';
		w = wbuf;
	    }

	    (*typeObjvPtr)++;
	    (*argObjvPtr)++;
	    if (w[0] == '$' || TclTypeFindParam(envPtr->params, w, len)
		    != NULL) {
		ERR(interp, "PARAM", "\"%s\" is a parameter: it takes no "
			"arguments", w);
		return TCL_ERROR;
	    }
	    {
		/* v17u : T(... ,(prédicat)) : le dernier argument entre
		 * parenthèses restreint le type T(...) */
		const char *pp, *pe;
		Tcl_Size restLen;

		if (SplitPredicate(a, alen, &restLen, &pp, &pe)) {
		    TclType *base;

		    if (restLen == 0) {
			if ((g = TclTypesFindGeneric(interp, envPtr->d, w,
				len)) != NULL) {
			    base = TclTypesInstantiate(interp, envPtr->d, g,
				    NULL, 0, envPtr);
			} else {
			    base = TclTypesResolve(interp, envPtr->d,
				    envPtr->selfName, envPtr->self, w, len);
			}
		    } else if ((len == 3 && memcmp(w, "int", 3) == 0)
			    || (len == 6 && (memcmp(w, "double", 6) == 0
			    || memcmp(w, "string", 6) == 0))) {
			base = TclTypesBinaryType(interp, envPtr->d, w, len, a,
				restLen, envPtr->params);
		    } else {
			ERR(interp, "PARAM", "a predicate (...) follows a type "
				"or the representation of int, double, string: "
				"%s(...) does not take one yet", w);
			return TCL_ERROR;
		    }
		    if (base == NULL) {
			return TCL_ERROR;
		    }
		    if (base == envPtr->d->tList || base == envPtr->d->tDict
			    || base->kind == TCLT_VAR) {
			ERR(interp, "PARAM", "a predicate on a whole %s is "
				"not supported yet: restrict each element "
				"with %s.T((...)), for example list.int(($ > 0))",
				w, w);
			return TCL_ERROR;
		    }
		    tp = TclTypesPredType(interp, envPtr->d, base, pp, pe - pp);
		    if (tp == NULL) {
			return TCL_ERROR;
		    }
		    PushItem(envPtr, SK_TYPE)->type = tp;
		    break;
		}
	    }
	    if ((len == 3 && memcmp(w, "int", 3) == 0)
		    || (len == 6 && (memcmp(w, "double", 6) == 0
		    || memcmp(w, "string", 6) == 0))) {
		/* int(u,16,be), double(32,le), string(utf-8,8) : le type de
		 * base avec sa représentation binaire (tclTypeGeneric.c) */

		tp = TclTypesBinaryType(interp, envPtr->d, w, len, a, alen,
			envPtr->params);
		if (tp == NULL) {
		    return TCL_ERROR;
		}
		PushItem(envPtr, SK_TYPE)->type = tp;
		break;
	    }
	    if ((g = TclTypesFindGeneric(interp, envPtr->d, w, len)) != NULL) {
		tp = TclTypesInstantiate(interp, envPtr->d, g, a, alen, envPtr);
		if (tp == NULL) {
		    return TCL_ERROR;
		}
		PushItem(envPtr, SK_TYPE)->type = tp;
		break;
	    }
	    if (len == 1 && w[0] == '*') {
		/* *(ORIGINE,REPR,options).T : un lien vers un T */

		TclBinLink *lk = NULL;

		if (ParseLinkArgs(interp, envPtr, a, alen, &lk) != TCL_OK) {
		    return TCL_ERROR;
		}
		it = PushItem(envPtr, SK_CTOR);
		it->type = envPtr->d->tLink;
		it->link = lk;
		break;
	    }
	    if (len == 2 && w[0] == 'a' && w[1] == 't') {
		/* at(EXPR).T : la valeur est à la position EXPR du fichier */

		Tcl_WideInt n;
		int z;
		TclBinDyn *dyn = NULL;

		if (TclTypesParseSize(interp, envPtr->d, "at", a, alen, 0, NULL,
			&n, &z, &dyn) != TCL_OK) {
		    return TCL_ERROR;
		}
		it = PushItem(envPtr, SK_CTOR);
		it->type = envPtr->d->tAt;
		if (dyn != NULL && dyn->kind == TCLDYN_EXPR) {
		    it->atExpr = dyn->expr;
		} else if (dyn == NULL) {
		    it->atExpr = TclTypesKeepText(envPtr->d, a, alen);
		} else {
		    ERR(interp, "ARITY", "at: a position is a number or an "
			    "expression with $field, not a type");
		    return TCL_ERROR;
		}
		break;
	    }
	    tp = TclTypesResolve(interp, envPtr->d, envPtr->selfName,
		    envPtr->self, w, len);
	    if (tp == NULL) {
		return TCL_ERROR;
	    }
	    if (tp->kind == TCLT_PRODUCT || ((tp->kind == TCLT_LIST
		    || tp->kind == TCLT_DICT) && tp != envPtr->d->tList
		    && tp != envPtr->d->tDict)) {
		/*
		 * v17i : T(chemin), le type d'une partie, comme $v(chemin) en
		 * est la valeur : le champ d'un produit (un struct), l'élément
		 * d'une liste (un tableau : un indice, end, *), la valeur d'un
		 * dict ; T(a.b) descend. Dans le chemin, S.v est le type de la
		 * variante v d'une somme. (S(v) seul garde son sens : la
		 * variante choisie.)
		 */
		tp = TypePathOf(interp, tp, a, alen, w, len);
		if (tp == NULL) {
		    return TCL_ERROR;
		}
		PushItem(envPtr, SK_TYPE)->type = tp;
		break;
	    }
	    if (tp->kind == TCLT_SUM) {
		/* S($champ) : la variante est choisie par ce champ */

		const char *q = a, *qe = a + alen;
		char *field;
		int isConst;

		while (q < qe && isspace(UCHAR(*q))) {
		    q++;
		}
		while (qe > q && isspace(UCHAR(qe[-1]))) {
		    qe--;
		}
		if (q < qe && *q != '$') {
		    /* S(nom) : variante CHOISIE (sélecteur constant) */

		    Tcl_Size vi;

		    isConst = 0;
		    for (vi = 0; vi < tp->nfields; vi++) {
			const char *vn = Tcl_GetString(tp->fields[vi].name);

			if (strlen(vn) == (size_t) (qe - q)
				&& memcmp(vn, q, qe - q) == 0) {
			    isConst = 1;
			    break;
			}
		    }
		    if (isConst) {
			field = TclTypesKeepText(envPtr->d, q, qe - q);
			tp = TclTypesMakeTagged(interp, envPtr->d, tp, field, 1);
			if (tp == NULL) {
			    return TCL_ERROR;
			}
			PushItem(envPtr, SK_TYPE)->type = tp;
			break;
		    }
		}
		if (q >= qe || *q != '$' || qe - q < 2) {
		    ERR(interp, "ARITY", "\"%s\" is a sum: write %s($field) to "
			    "choose its variant by the value of a field", w, w);
		    return TCL_ERROR;
		}
		field = TclTypesKeepText(envPtr->d, q + 1, qe - q - 1);
		isConst = 0;
		if (envPtr->params != NULL) {
		    /* S($k) où k est un paramètre de valeur lié : le
		     * sélecteur est alors CONSTANT (le nom de la variante). */

		    Tcl_Size pi;

		    for (pi = 0; pi < envPtr->params->n; pi++) {
			const TypeParam *pp = &envPtr->params->p[pi];

			if (!pp->isType && !pp->isCmd && pp->value != NULL
				&& strcmp(Tcl_GetString(pp->name), field) == 0) {
			    field = TclTypesKeepText(envPtr->d,
				    Tcl_GetString(pp->value),
				    (Tcl_Size) strlen(Tcl_GetString(pp->value)));
			    isConst = 1;
			    break;
			}
		    }
		}
		tp = TclTypesMakeTagged(interp, envPtr->d, tp, field, isConst);
		if (tp == NULL) {
		    return TCL_ERROR;
		}
		PushItem(envPtr, SK_TYPE)->type = tp;
		break;
	    }
	    if ((tp != envPtr->d->tList) && (tp != envPtr->d->tDict)
		    && (tp != envPtr->d->tVar)) {
		ERR(interp, "ARITY", "\"%s\": only list, dict, var and "
			"parameterized types take arguments", w);
		return TCL_ERROR;
	    }
	    it = PushItem(envPtr, SK_CTOR);
	    it->type = tp;
	    if (tp == envPtr->d->tVar) {
		if (ParseVarArgs(interp, a, alen, &it->arity) != TCL_OK) {
		    return TCL_ERROR;
		}
	    } else if (tp == envPtr->d->tList) {
		int rr = ParseListRange(interp, a, alen, &it->lenMin,
			&it->lenMax);

		if (rr == TCL_ERROR) {
		    return TCL_ERROR;
		}
		if (rr == TCL_OK) {
		    it->lenRange = 1;	/* v17g : list(LO:HI) */
		} else if (ParseListArity(interp, envPtr, a, alen, &it->arity,
			&it->dyn) != TCL_OK) {
		    return TCL_ERROR;
		}
	    } else if (ParseDictKeys(interp, envPtr, a, alen, &it->dkeys,
		    &it->nd) != TCL_OK) {
		return TCL_ERROR;
	    }
	    break;
	}
	case OT_NAME: {
	    TypeItem *it = PushItem(envPtr, SK_NAME);

	    SetRef(&it->obj, **nameObjvPtr);
	    (*nameObjvPtr)++;
	    break;
	}
	case OT_VALUE:
	case OT_SCRIPT:
	case OT_VARIABLE: {
	    TypeItem *it = PushItem(envPtr, SK_VALUE);

	    it->vkind = (next == OT_SCRIPT) ? VK_SCRIPT
		    : (next == OT_VARIABLE) ? VK_VARIABLE : VK_LITERAL;
	    SetRef(&it->obj, **valueObjvPtr);
	    (*valueObjvPtr)++;
	    break;
	}
	default:
	    nodePtr = nodes + next;		/* sous-arbre : on descend */
	}
	if (mp != NULL) {
	    /* v18b : T/v/w : les membres s'appliquent au type de l'opérande
	     * (ils lient plus fort que « . » : list.temp/celsius) */
	    TypeItem *top = ITEMS(envPtr) + envPtr->nStack - 1;
	    TclType *mt = NULL;

	    code = ResolveCtor(interp, envPtr, top);
	    if (code == TCL_OK && (top->kind != SK_TYPE || top->type == NULL)) {
		ERR(interp, "BADMEMBER", "\"%.*s\" follows no type", (int) ml,
			mp);
		code = TCL_ERROR;
	    }
	    if (code == TCL_OK) {
		mt = TclTypeMember(interp, envPtr->d, top->type, mp, ml);
		if (mt == NULL) {
		    code = TCL_ERROR;
		} else {
		    top->type = mt;
		}
	    }
	    mp = NULL;
	    if (code != TCL_OK) {
		return TCL_ERROR;
	    }
	}
    }
}

/* --------------------------------------------------------------------
 * TclCompileType --
 *
 *	Analyse un type puis le "compile" : le résultat est un descripteur
 *	interné, rendu dans envPtr->result. Si envPtr->into est non NULL, un
 *	produit ou une somme racine y est versé (type nominal de "type def").
 *
 * Résultat : TCL_OK ou TCL_ERROR (message dans interp si non NULL).
 * -------------------------------------------------------------------- */

int
TclCompileType(
    Tcl_Interp *interp,
    const char *script,
    Tcl_Size numBytes,
    TypeEnv *envPtr)
{
    OpNode *opTree = NULL;
    Tcl_Obj *typeList, *nameList, *valueList, *argList;
    int code;

    envPtr->result = NULL;
    envPtr->stack = NULL;
    envPtr->nStack = envPtr->capStack = 0;

    TclNewObj(typeList);
    TclNewObj(nameList);
    TclNewObj(valueList);
    TclNewObj(argList);
    Tcl_IncrRefCount(typeList);
    Tcl_IncrRefCount(nameList);
    Tcl_IncrRefCount(valueList);
    Tcl_IncrRefCount(argList);

    code = ParseType(interp, script, numBytes, &opTree, typeList, nameList,
	    valueList, argList);
    if (code == TCL_OK) {
	Tcl_Size objc;
	Tcl_Obj **typeObjv, **nameObjv, **valueObjv, **argObjv;
	Tcl_Obj *const *tv, *const *nv, *const *vv, *const *av;

	Tcl_ListObjGetElements(NULL, typeList, &objc, &typeObjv);
	Tcl_ListObjGetElements(NULL, nameList, &objc, &nameObjv);
	Tcl_ListObjGetElements(NULL, valueList, &objc, &valueObjv);
	Tcl_ListObjGetElements(NULL, argList, &objc, &argObjv);
	tv = typeObjv;
	nv = nameObjv;
	vv = valueObjv;
	av = argObjv;

	code = TclCompileTypeTree(interp, opTree, 0, &tv, &nv, &vv, &av,
		envPtr);
	if (code == TCL_OK) {
	    /* La racine : il reste exactement un élément. */

	    TypeItem it = PopItem(envPtr);

	    code = FinishItem(interp, envPtr, &it, envPtr->into,
		    &envPtr->result);
	    ReleaseItem(&it);
	}
	Tcl_Free(opTree);
    }
    ClearStack(envPtr);
    Tcl_DecrRefCount(argList);
    Tcl_DecrRefCount(valueList);
    Tcl_DecrRefCount(nameList);
    Tcl_DecrRefCount(typeList);
    return code;
}
