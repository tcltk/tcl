/*
 * tclAnnotNotes.c --
 *
 *	Les notes des valeurs annotées : leur texte (une forêt de chemins,
 *	v18h), sa lecture en arbre et les commandes note, annotate,
 *	annotated (v18i). TIP « Annotations ».
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypes.h"
#include "tclAnnotInt.h"
#include "tclAnnot.h"

/* --------------------------------------------------------------------
 * v18h : le texte des notes (la syntaxe de exemples/texte_enrichi,
 * te::LireNotes) : « , » sépare des sœurs, « . » descend, « (…) » groupe
 * des enfants, « = » donne une valeur à une feuille, "…" cite. Le texte est
 * lu en feuilles {chemin aValeur valeur} ; la dernière l'emporte : une
 * feuille retire ce qui est sur son chemin, au-dessus comme au-dessous
 * (comme un raccourci CSS remet à zéro ses propriétés détaillées). Chaque
 * feuille est rangée comme une note, sous sa forme canonique : a.b=v.
 * -------------------------------------------------------------------- */

static int
NoteDelim(int c)
{
    return c == ',' || c == '.' || c == '(' || c == ')' || c == '='
	    || c == '"' || c == '\\' || c == ' ' || c == '\t' || c == '\n'
	    || c == '\r' || c == '\0';
}

typedef struct {
    const char *s;
    Tcl_Size len, i;
    Tcl_Obj *leaves;		/* liste de {chemin aValeur valeur} */
    const char *err;
    Tcl_Interp *subst;		/* v18j : =$nom, =[script] substitués (une
				 * valeur entière, jamais relue), dans la
				 * portée courante ; NULL : littéral */
    int failed;			/* l'erreur est dans subst (variable,
				 * script) */
} NoteParse;

/* v18i : une valeur =$nom, =${nom} ou =[script]. NULL en cas d'erreur. */
static Tcl_Obj *
NoteSubstValue(NoteParse *np)
{
    const char *s = np->s;
    Tcl_Size i = np->i, j;
    Tcl_Obj *r;

    if (s[i] == '$') {
	Tcl_Obj *name;

	if (i + 1 < np->len && s[i + 1] == '{') {
	    for (j = i + 2; j < np->len && s[j] != '}'; j++) {
	    }
	    if (j >= np->len) {
		np->err = "missing close-brace for variable name";
		return NULL;
	    }
	    name = Tcl_NewStringObj(s + i + 2, j - i - 2);
	    j++;
	} else {
	    for (j = i + 1; j < np->len && (isalnum(UCHAR(s[j]))
		    || s[j] == '_' || s[j] == ':' || UCHAR(s[j]) >= 0x80); j++) {
	    }
	    if (j == i + 1) {
		np->err = "variable name expected";
		return NULL;
	    }
	    name = Tcl_NewStringObj(s + i + 1, j - i - 1);
	}
	Tcl_IncrRefCount(name);
	r = Tcl_ObjGetVar2(np->subst, name, NULL, TCL_LEAVE_ERR_MSG);
	Tcl_DecrRefCount(name);
	if (r == NULL) {
	    np->failed = 1;
	    return NULL;
	}
	np->i = j;
	return Tcl_DuplicateObj(r);
    } else {			/* [script] : jusqu'au crochet apparié */
	int depth = 0, braces = 0;

	for (j = i; j < np->len; j++) {
	    if (s[j] == '\\') {
		j++;
		continue;
	    }
	    if (s[j] == '{') {
		braces++;
	    } else if (s[j] == '}' && braces > 0) {
		braces--;
	    } else if (braces == 0 && s[j] == '[') {
		depth++;
	    } else if (braces == 0 && s[j] == ']' && --depth == 0) {
		break;
	    }
	}
	if (j >= np->len) {
	    np->err = "missing close-bracket";
	    return NULL;
	}
	if (Tcl_EvalEx(np->subst, s + i + 1, j - i - 1, 0) != TCL_OK) {
	    np->failed = 1;
	    return NULL;
	}
	r = Tcl_DuplicateObj(Tcl_GetObjResult(np->subst));
	Tcl_ResetResult(np->subst);
	np->i = j + 1;
	return r;
    }
}

/* 6 décembre : les blancs (espaces, tabulations, sauts de ligne) autour des
 * jetons sont ignorés hors guillemets ; ils n'avaient aucun sens. */
static void
NoteSkipWs(NoteParse *np)
{
    while (np->i < np->len && (np->s[np->i] == ' ' || np->s[np->i] == '\t'
	    || np->s[np->i] == '\n' || np->s[np->i] == '\r')) {
	np->i++;
    }
}

static Tcl_Obj *
NoteToken(NoteParse *np)
{
    const char *s = np->s;

    NoteSkipWs(np);

    if (np->i < np->len && s[np->i] == '"') {
	Tcl_DString ds;
	Tcl_Size j = np->i + 1;

	Tcl_DStringInit(&ds);
	while (j < np->len && s[j] != '"') {
	    if (s[j] == '\\') {
		char buf[8];
		int used;
		Tcl_Size n = Tcl_UtfBackslash(s + j, &used, buf);

		Tcl_DStringAppend(&ds, buf, n);
		j += used;
	    } else {
		Tcl_DStringAppend(&ds, s + j, 1);
		j++;
	    }
	}
	if (j >= np->len) {
	    Tcl_DStringFree(&ds);
	    np->err = "missing close-quote";
	    return NULL;
	}
	np->i = j + 1;
	{
	    Tcl_Obj *r = Tcl_NewStringObj(Tcl_DStringValue(&ds),
		    Tcl_DStringLength(&ds));

	    Tcl_DStringFree(&ds);
	    return r;
	}
    } else {
	Tcl_Size j = np->i;

	while (j < np->len && !NoteDelim(UCHAR(s[j]))) {
	    j++;
	}
	if (j == np->i) {
	    np->err = "name expected";
	    return NULL;
	}
	{
	    Tcl_Obj *r = Tcl_NewStringObj(s + np->i, j - np->i);

	    np->i = j;
	    return r;
	}
    }
}

/* La dernière l'emporte : retirer les feuilles dont le chemin est un
 * préfixe du nouveau, ou l'a pour préfixe. */
static void
NoteLeafAdd(Tcl_Obj *leaves, Tcl_Obj *leaf)
{
    Tcl_Obj **lv, *path, **pv, *op, **ov;
    Tcl_Size n, i, pn, on, m, k;
    Tcl_Obj *keep = Tcl_NewListObj(0, NULL);

    Tcl_ListObjIndex(NULL, leaf, 0, &path);
    Tcl_ListObjGetElements(NULL, path, &pn, &pv);
    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_ListObjIndex(NULL, lv[i], 0, &op);
	Tcl_ListObjGetElements(NULL, op, &on, &ov);
	m = pn < on ? pn : on;
	for (k = 0; k < m; k++) {
	    if (strcmp(Tcl_GetString(pv[k]), Tcl_GetString(ov[k])) != 0) {
		break;
	    }
	}
	if (k < m) {
	    Tcl_ListObjAppendElement(NULL, keep, lv[i]);
	}
    }
    Tcl_ListObjAppendElement(NULL, keep, leaf);
    Tcl_ListObjReplace(NULL, leaves, 0, n, 0, NULL);
    Tcl_ListObjGetElements(NULL, keep, &n, &lv);
    Tcl_ListObjReplace(NULL, leaves, 0, 0, n, lv);
    Tcl_DecrRefCount(keep);
}

static int NoteSuite(NoteParse *np, Tcl_Obj *prefix);

static int
NoteOne(NoteParse *np, Tcl_Obj *prefix)
{
    Tcl_Obj *path = Tcl_DuplicateObj(prefix), *tok, *leaf;
    Tcl_Obj *val = NULL;

    Tcl_IncrRefCount(path);
    tok = NoteToken(np);
    if (tok == NULL) {
	Tcl_DecrRefCount(path);
	return 0;
    }
    Tcl_ListObjAppendElement(NULL, path, tok);
    NoteSkipWs(np);
    while (np->i < np->len && np->s[np->i] == '.') {
	np->i++;
	NoteSkipWs(np);
	if (np->i < np->len && np->s[np->i] == '(') {
	    np->i++;
	    if (!NoteSuite(np, path)) {
		Tcl_DecrRefCount(path);
		return 0;
	    }
	    NoteSkipWs(np);
	    if (np->i >= np->len || np->s[np->i] != ')') {
		np->err = "missing \")\"";
		Tcl_DecrRefCount(path);
		return 0;
	    }
	    np->i++;
	    NoteSkipWs(np);
	    Tcl_DecrRefCount(path);
	    return 1;
	}
	tok = NoteToken(np);
	if (tok == NULL) {
	    Tcl_DecrRefCount(path);
	    return 0;
	}
	Tcl_ListObjAppendElement(NULL, path, tok);
	NoteSkipWs(np);
    }
    if (np->i < np->len && np->s[np->i] == '=') {
	np->i++;
	NoteSkipWs(np);
	val = (np->subst != NULL && np->i < np->len
		&& (np->s[np->i] == '$' || np->s[np->i] == '['))
		? NoteSubstValue(np) : NoteToken(np);
	if (val == NULL) {
	    Tcl_DecrRefCount(path);
	    return 0;
	}
	NoteSkipWs(np);
    }
    leaf = Tcl_NewListObj(0, NULL);
    Tcl_ListObjAppendElement(NULL, leaf, path);
    Tcl_ListObjAppendElement(NULL, leaf, Tcl_NewBooleanObj(val != NULL));
    Tcl_ListObjAppendElement(NULL, leaf, val ? val : Tcl_NewObj());
    Tcl_IncrRefCount(leaf);
    NoteLeafAdd(np->leaves, leaf);
    Tcl_DecrRefCount(leaf);
    Tcl_DecrRefCount(path);
    return 1;
}

static int
NoteSuite(NoteParse *np, Tcl_Obj *prefix)
{
    while (1) {
	if (!NoteOne(np, prefix)) {
	    return 0;
	}
	NoteSkipWs(np);
	if (np->i >= np->len || np->s[np->i] != ',') {
	    return 1;
	}
	np->i++;
    }
}

/* Lit un texte de notes en feuilles (liste neuve, sans référence), ou NULL
 * (message dans interp s'il n'est pas NULL). Un texte vide : aucune feuille. */
static Tcl_Obj *NotesParseEx(Tcl_Interp *interp, Tcl_Obj *textObj,
	Tcl_Interp *subst);

Tcl_Obj *
TclAnnotNotesParse(Tcl_Interp *interp, Tcl_Obj *textObj)
{
    return NotesParseEx(interp, textObj, NULL);
}

static Tcl_Obj *
NotesParseEx(Tcl_Interp *interp, Tcl_Obj *textObj, Tcl_Interp *subst)
{
    NoteParse np;
    Tcl_Obj *prefix;
    int ok;

    np.s = Tcl_GetStringFromObj(textObj, &np.len);
    np.i = 0;
    np.err = NULL;
    np.subst = subst;
    np.failed = 0;
    np.leaves = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(np.leaves);
    NoteSkipWs(&np);
    if (np.i == np.len) {		/* vide, ou seulement des blancs */
	np.leaves->refCount--;
	return np.leaves;
    }
    prefix = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(prefix);
    ok = NoteSuite(&np, prefix);
    Tcl_DecrRefCount(prefix);
    if (ok && np.i < np.len) {
	np.err = "unexpected character";
	ok = 0;
    }
    if (!ok) {
	if (np.failed) {
	    /* le message de la variable ou du script est dans subst */
	} else if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "bad notes \"%s\": %s at %" TCL_SIZE_MODIFIER "d",
		    np.s, np.err, np.i));
	    Tcl_SetErrorCode(interp, "TCL", "NOTE", "SYNTAX", (char *) NULL);
	}
	Tcl_DecrRefCount(np.leaves);
	return NULL;
    }
    np.leaves->refCount--;
    return np.leaves;
}

static void
NoteAppendWord(Tcl_Obj *res, Tcl_Obj *w)
{
    Tcl_Size l, k;
    const char *s = Tcl_GetStringFromObj(w, &l);
    int bare = l > 0;

    for (k = 0; k < l && bare; k++) {
	if (NoteDelim(UCHAR(s[k])) || UCHAR(s[k]) < 32
		|| s[k] == '$' || s[k] == '[') {
	    bare = 0;		/* v18j : jamais resubstitué */
	}
    }
    if (bare) {
	Tcl_AppendToObj(res, s, l);
	return;
    }
    Tcl_AppendToObj(res, "\"", 1);
    for (k = 0; k < l; ) {
	unsigned char c = UCHAR(s[k]);

	if (c == '\\' || c == '"') {
	    Tcl_AppendToObj(res, "\\", 1);
	    Tcl_AppendToObj(res, s + k, 1);
	} else if (c == '\n') {
	    Tcl_AppendToObj(res, "\\n", 2);
	} else if (c == '\t') {
	    Tcl_AppendToObj(res, "\\t", 2);
	} else if (c < 32) {
	    Tcl_AppendPrintfToObj(res, "\\u%04x", c);
	} else if (c >= 0x80) {
	    /* v18i : un caractère UTF-8 entier, jamais octet par octet */
	    const char *nx = Tcl_UtfNext(s + k);

	    Tcl_AppendToObj(res, s + k, nx - (s + k));
	    k = nx - s;
	    continue;
	} else {
	    Tcl_AppendToObj(res, s + k, 1);
	}
	k++;
    }
    Tcl_AppendToObj(res, "\"", 1);
}

/* La forme canonique d'une feuille : a.b=v (objet neuf). */
Tcl_Obj *
TclAnnotNoteLeafText(Tcl_Obj *leaf)
{
    Tcl_Obj *path, *has, *val, **pv, *res = Tcl_NewObj();
    Tcl_Size pn, k;
    int hv = 0;

    Tcl_ListObjIndex(NULL, leaf, 0, &path);
    Tcl_ListObjIndex(NULL, leaf, 1, &has);
    Tcl_ListObjIndex(NULL, leaf, 2, &val);
    Tcl_GetBooleanFromObj(NULL, has, &hv);
    Tcl_ListObjGetElements(NULL, path, &pn, &pv);
    for (k = 0; k < pn; k++) {
	if (k > 0) {
	    Tcl_AppendToObj(res, ".", 1);
	}
	NoteAppendWord(res, pv[k]);
    }
    if (hv) {
	Tcl_AppendToObj(res, "=", 1);
	NoteAppendWord(res, val);
    }
    return res;
}

/* La feuille d'une note déjà rangée (relue ; à défaut, son texte entier
 * comme un nom). */
static Tcl_Obj *
NoteLeafOf(Tcl_Obj *note)
{
    Tcl_Obj *l = TclAnnotNotesParse(NULL, note), *leaf;
    Tcl_Size n = 0;

    if (l != NULL) {
	Tcl_IncrRefCount(l);
	Tcl_ListObjLength(NULL, l, &n);
    }
    if (l != NULL && n == 1) {
	Tcl_ListObjIndex(NULL, l, 0, &leaf);
	Tcl_IncrRefCount(leaf);
	Tcl_DecrRefCount(l);
	leaf->refCount--;
	return leaf;
    }
    if (l != NULL) {
	Tcl_DecrRefCount(l);
    }
    leaf = Tcl_NewListObj(0, NULL);
    Tcl_ListObjAppendElement(NULL, leaf, Tcl_NewListObj(1, &note));
    Tcl_ListObjAppendElement(NULL, leaf, Tcl_NewBooleanObj(0));
    Tcl_ListObjAppendElement(NULL, leaf, Tcl_NewObj());
    return leaf;
}

/* note has / delete NOM : la note elle-même, ou une feuille sous ce chemin
 * (NOM.x...) ou qui le porte avec une valeur (NOM=v). */
static int
NoteMatches(Tcl_Obj *note, Tcl_Obj *name)
{
    Tcl_Size nl, ml;
    const char *n = Tcl_GetStringFromObj(note, &nl);
    const char *m = Tcl_GetStringFromObj(name, &ml);

    if (nl == ml && memcmp(n, m, nl) == 0) {
	return 1;
    }
    return nl > ml && memcmp(n, m, ml) == 0 && (n[ml] == '=' || n[ml] == '.');
}

/*
 * v18j : le texte d'une annotation écrite, {…}mot. Comme le texte d'expr,
 * il est littéral pour le parseur ; c'est la machinerie des annotations qui
 * substitue les valeurs de notes =$nom et =[script], au moment où le mot
 * est évalué, dans la portée de celui qui l'a écrit. Chaque substitution
 * est une valeur entière, jamais relue. Ailleurs (un type, un chemin, une
 * clé), $ garde son sens : list($n).f64le. Rend le texte (le même objet si
 * rien n'est à substituer), ou NULL (message dans interp).
 */
Tcl_Obj *
TclAnnotSubstText(Tcl_Interp *interp, Tcl_Obj *text)
{
    Tcl_Size len, hs, hl;
    const char *s = Tcl_GetStringFromObj(text, &len);
    Tcl_Obj *notesPart, *leaves, **lv, *res;
    Tcl_Size n, i;
    int r;

    if (interp == NULL) {
	return text;
    }
    /* 13 décembre : {{T}(forêt)}, {(forêt)} : la forêt est vérifiée, et
     * ses valeurs =$nom, =[script] substituées */
    r = TclAnnotSections(interp, s, len, &hs, &hl, &notesPart);
    if (r < 0) {
	return NULL;
    }
    if (r == 0) {
	Tcl_Size at = TclAnnotLegacyAt(s, len);

	if (at > 0) {
	    TclAnnotLegacyAtError(interp, s, len, at);	/* {T@notes} */
	    return NULL;
	}
	return text;
    }
    if (notesPart == NULL) {
	return text;			/* {{T}()} : rien à lire */
    }
    Tcl_IncrRefCount(notesPart);
    leaves = NotesParseEx(interp, notesPart, interp);
    Tcl_DecrRefCount(notesPart);
    if (leaves == NULL) {
	return NULL;
    }
    Tcl_IncrRefCount(leaves);
    res = Tcl_NewObj();
    if (hl > 0) {
	Tcl_AppendToObj(res, "{", 1);
	Tcl_AppendToObj(res, s + hs, hl);
	Tcl_AppendToObj(res, "}", 1);
    }
    Tcl_AppendToObj(res, "(", 1);
    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_Obj *lt = TclAnnotNoteLeafText(lv[i]);

	if (i > 0) {
	    Tcl_AppendToObj(res, ",", 1);
	}
	Tcl_AppendObjToObj(res, lt);
	TclDiscard(lt);
    }
    Tcl_AppendToObj(res, ")", 1);
    Tcl_DecrRefCount(leaves);
    return res;
}

/* La valeur v avec les notes newN (liste de textes), toutes expirées (des
 * données) ; contenu et type résolu inchangés. Objet neuf. */
static Tcl_Obj *
ValueWithNotes(Tcl_Interp *interp, Tcl_Obj *v, Tcl_Obj *newN)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(v, ir_);
    Tcl_Obj *t = NULL, *nl, *content = v, *res;
    Tcl_Size k = 0;

    if (ir != NULL) {
	TclAnnotViewTN(ir, &t, &nl);
	if (t != NULL && !TclAnnotIsTypeRef(t)) {
	    t = NULL;
	}
	content = ir->v;
    }
    Tcl_ListObjLength(NULL, newN, &k);
    if (k == 0) {
	if (t == NULL) {
	    return Tcl_DuplicateObj(content);
	}
	return TclAnnotMake(Tcl_DuplicateObj(content), TclAnnotStateObj(t, NULL));
    }
    res = TclAnnotMake(Tcl_DuplicateObj(content), TclAnnotStateObj(t, newN));
    Tcl_IncrRefCount(res);
    TclAnnotExpire(interp, res);	/* des données, pas des options */
    res->refCount--;
    return res;
}

/* Les notes d'une valeur, sans les marques d'expiration (liste neuve). */
static Tcl_Obj *
NotesOf(Tcl_Obj *v)
{
    Tcl_Obj *all = TclAnnotPendingOfEx(v, 0, 1), **ev, *res = Tcl_NewListObj(0, NULL);
    Tcl_Size n, i, el;

    Tcl_IncrRefCount(all);
    Tcl_ListObjGetElements(NULL, all, &n, &ev);
    for (i = 0; i < n; i++) {
	(void) Tcl_GetStringFromObj(ev[i], &el);
	if (el > 0) {
	    Tcl_ListObjAppendElement(NULL, res, ev[i]);
	}
    }
    Tcl_DecrRefCount(all);
    return res;
}

/* --------------------------------------------------------------------
 * 6 décembre : les sections d'un préfixe d'annotation.
 *
 *	{T{ }couleur=rouge}x	T, puis les notes
 *	{T{notes}a{notes}b}x	des sections nommées par leur genre
 *	{{ }a,b}x		des notes seules (jamais lues comme un type)
 *	{T{ }}x			le type seul, explicitement
 *
 * Une section s'ouvre par un groupe d'accolades du premier niveau (hors
 * parenthèses, crochets et guillemets) : blanc
 * (vide, espaces, tabulations, sauts de ligne), ou un nom de genre collé à
 * ce qui précède (le type, ou la section précédente). Dans un type, un
 * groupe blanc est toujours une erreur (« empty group ») et un groupe collé
 * à un opérande aussi ; dans les notes, les accolades ne servent pas (on
 * cite par guillemets ; =[…] et =${…} sont sautés) : aucun texte valide
 * ne change de sens. Le seul genre connu aujourd'hui est « notes » (le
 * blanc) ; un autre nom est réservé (refusé).
 * -------------------------------------------------------------------- */

static int
SectBlank(const char *s, Tcl_Size n)
{
    Tcl_Size i;

    for (i = 0; i < n; i++) {
	if (s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r') {
	    return 0;
	}
    }
    return 1;
}

/* Fin (indice de l'accolade fermante) du groupe qui s'ouvre en s[i], ou
 * -1. Les guillemets et les crochets sont sautés. */
static Tcl_Size
SectGroupEnd(const char *s, Tcl_Size len, Tcl_Size i)
{
    int depth = 0, quote = 0;

    for (; i < len; i++) {
	char c = s[i];

	if (c == '\\' && i + 1 < len) {
	    i++;
	} else if (quote) {
	    quote = (c != '"');
	} else if (c == '"') {
	    quote = 1;
	} else if (c == '{') {
	    depth++;
	} else if (c == '}' && --depth == 0) {
	    return i;
	}
    }
    return -1;
}

/* Le caractère c termine-t-il un opérande (une section peut s'y coller) ? */
static int
SectGlued(char c)
{
    return isalnum(UCHAR(c)) || c == '_' || c == ')' || c == '>'
	    || c == '"' || c == '}' || c == ':' || (c & 0x80);
}

/* Le contenu d'un groupe est-il un nom de genre ? */
static int
SectName(const char *s, Tcl_Size n)
{
    Tcl_Size i;

    if (n == 0 || !(isalpha(UCHAR(s[0])) || s[0] == '_')) {
	return 0;
    }
    for (i = 1; i < n; i++) {
	if (!(isalnum(UCHAR(s[i])) || s[i] == '_' || s[i] == ':')) {
	    return 0;
	}
    }
    return 1;
}

/*
 * Coupe le texte d'un préfixe : *headLenPtr reçoit la longueur de la tête
 * (le type, l'étiquette…), *notesPtr le texte des notes (sections jointes
 * par des virgules ; NULL s'il n'y en a pas ; compte 0). Rend 0 sans
 * section, 1 avec, -1 en cas d'erreur (message dans interp s'il n'est pas
 * NULL).
 */
static int
OldSections(Tcl_Interp *interp, const char *s, Tcl_Size len,
	Tcl_Size *headLenPtr, Tcl_Obj **notesPtr)
{
    Tcl_Size i, head = -1, start = 0, e = -1;
    int quote = 0, brack = 0, paren = 0, inSect = 0;
    Tcl_Obj *notes = NULL;

    *notesPtr = NULL;
    *headLenPtr = len;
    if (memchr(s, '{', len) == NULL) {
	return 0;
    }
    for (i = 0; i <= len; i++) {
	char c = (i < len) ? s[i] : '\0';
	int open = 0, blank = 0;

	if (i < len && c == '\\' && i + 1 < len) {
	    i++;
	    continue;
	}
	if (i < len && quote) {
	    quote = (c != '"');
	    continue;
	}
	if (i < len && c == '"') {
	    quote = 1;
	    continue;
	}
	if (i < len && c == '[') {
	    brack++;
	    continue;
	}
	if (i < len && c == ']' && brack > 0) {
	    brack--;
	    continue;
	}
	if (i < len && c == '(') {
	    paren++;		/* un prédicat ((… {} …)) : pas du premier niveau */
	    continue;
	}
	if (i < len && c == ')' && paren > 0) {
	    paren--;
	    continue;
	}
	if (i < len && (brack > 0 || paren > 0 || c != '{')) {
	    if (inSect && c == '$' && i + 1 < len && s[i + 1] == '{') {
		e = SectGroupEnd(s, len, i + 1);	/* =${nom} */
		if (e > 0) {
		    i = e;
		}
	    }
	    continue;
	}
	if (i < len) {
	    e = SectGroupEnd(s, len, i);
	    if (e < 0) {
		break;			/* mal formé : la tête dira l'erreur */
	    }
	    blank = SectBlank(s + i + 1, e - i - 1);
	    open = blank || ((inSect || (i > 0 && SectGlued(s[i - 1])))
		    && SectName(s + i + 1, e - i - 1));
	    if (!open && inSect) {
		if (interp != NULL) {
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			    "bad annotation \"%.*s\": braces in a section of "
			    "notes (quote the value)", (int) len, s));
		    Tcl_SetErrorCode(interp, "TCL", "NOTE", "SYNTAX",
			    (char *) NULL);
		}
		if (notes != NULL) {
		    Tcl_DecrRefCount(notes);
		}
		return -1;
	    }
	    if (!open) {
		i = e;			/* un groupe du type : opaque */
		continue;
	    }
	    if (!blank && !((e - i - 1) == 5
		    && memcmp(s + i + 1, "notes", 5) == 0)) {
		if (interp != NULL) {
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			    "unknown kind of metadata \"%.*s\" in annotation "
			    "\"%.*s\": a section is {} (notes) or {notes}",
			    (int) (e - i - 1), s + i + 1, (int) len, s));
		    Tcl_SetErrorCode(interp, "TCL", "NOTE", "KIND",
			    (char *) NULL);
		}
		if (notes != NULL) {
		    Tcl_DecrRefCount(notes);
		}
		return -1;
	    }
	}
	/* fin d'une section (ou du texte) */
	if (inSect && !SectBlank(s + start, i - start)) {
	    if (notes == NULL) {
		notes = Tcl_NewObj();
		Tcl_IncrRefCount(notes);
	    } else {
		Tcl_AppendToObj(notes, ",", 1);
	    }
	    Tcl_AppendToObj(notes, s + start, i - start);
	}
	if (i == len) {
	    break;
	}
	if (head < 0) {
	    head = i;
	}
	inSect = 1;
	i = e;
	start = e + 1;
    }
    if (head < 0) {
	if (notes != NULL) {
	    Tcl_DecrRefCount(notes);
	}
	return 0;
    }
    *headLenPtr = head;
    if (notes != NULL) {
	notes->refCount--;
	*notesPtr = notes;
    }
    return 1;
}

/* Fin (indice de la parenthèse fermante) du groupe qui s'ouvre en s[i], ou
 * -1. Guillemets, crochets et accolades sautés. */
static Tcl_Size
ParenEnd(const char *s, Tcl_Size len, Tcl_Size i)
{
    int depth = 0, quote = 0, brack = 0, brace = 0;

    for (; i < len; i++) {
	char c = s[i];

	if (c == '\\' && i + 1 < len) {
	    i++;
	} else if (quote) {
	    quote = (c != '"');
	} else if (c == '"') {
	    quote = 1;
	} else if (c == '[') {
	    brack++;
	} else if (c == ']' && brack > 0) {
	    brack--;
	} else if (c == '{') {
	    brace++;
	} else if (c == '}' && brace > 0) {
	    brace--;
	} else if (brack > 0 || brace > 0) {
	    continue;
	} else if (c == '(') {
	    depth++;
	} else if (c == ')' && --depth == 0) {
	    return i;
	}
    }
    return -1;
}

/*
 * 13 décembre : le texte d'un préfixe d'annotation, et ses notes.
 *
 *	{(forêt)}x		des notes seules (le type vide)
 *	{{T}(forêt)}x		le type T et ses notes
 *	{T}x			le type seul (aucune note)
 *
 * La forêt est en syntaxe de notes (noms, chemins a.b, groupes a.(b,c),
 * valeurs =v, notes d'instrument @nom). *headStartPtr et *headLenPtr
 * reçoivent la place de la tête dans s (T, ou vide), *notesPtr le texte de
 * la forêt (NULL si vide ; compte 0). Rend 0 sans notes, 1 avec, -1 en cas
 * d'erreur (message dans interp s'il n'est pas NULL) : les formes retirées
 * ({T{ }n}, {T{notes}n}, {{ }n}) donnent la nouvelle écriture.
 */
int
TclAnnotSections(Tcl_Interp *interp, const char *s, Tcl_Size len,
	Tcl_Size *headStartPtr, Tcl_Size *headLenPtr, Tcl_Obj **notesPtr)
{
    Tcl_Size hs = -1, hl = 0, ps = -1, e;
    Tcl_Obj *old = NULL;
    int r;

    *notesPtr = NULL;
    *headStartPtr = 0;
    *headLenPtr = len;
    if (len >= 2 && s[0] == '(' && ParenEnd(s, len, 0) == len - 1) {
	hs = 0;
	hl = 0;
	ps = 0;
    } else if (len >= 4 && s[0] == '{'
	    && (e = SectGroupEnd(s, len, 0)) > 0 && e + 1 < len
	    && s[e + 1] == '(' && ParenEnd(s, len, e + 1) == len - 1) {
	hs = 1;
	hl = e - 1;
	ps = e + 1;
    }
    if (hs >= 0) {
	*headStartPtr = hs;
	*headLenPtr = hl;
	if (!SectBlank(s + ps + 1, len - ps - 2)) {
	    *notesPtr = Tcl_NewStringObj(s + ps + 1, len - ps - 2);
	}
	return 1;
    }
    r = OldSections(interp, s, len, &hl, &old);
    if (r == 1) {
	/* une forme retirée : la nouvelle écriture */
	if (interp != NULL) {
	    Tcl_Obj *nw = Tcl_NewObj();

	    if (hl > 0) {
		Tcl_AppendPrintfToObj(nw, "{%.*s}", (int) hl, s);
	    }
	    Tcl_AppendPrintfToObj(nw, "(%s)", old ? Tcl_GetString(old) : "");
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "notes are now written in parentheses: {%.*s} is now "
		    "written {%s}", (int) len, s, Tcl_GetString(nw)));
	    Tcl_SetErrorCode(interp, "TCL", "NOTE", "OLDFORM", (char *) NULL);
	    Tcl_DecrRefCount(nw);
	}
	TclDiscard(old);
	return -1;
    }
    TclDiscard(old);
    return r;
}

/*
 * v18k : la valeur v avec, en plus de ses notes, les notes de la liste
 * texts (des données, expirées, jamais lues comme des types) ; la dernière
 * l'emporte. Chaque élément de texts : {arbre texte}. Pour type parse, qui
 * relit {T{ }notes}. Objet neuf.
 */
Tcl_Obj *
TclAnnotAddNotes(Tcl_Interp *interp, Tcl_Obj *v, Tcl_Obj *texts)
{
    Tcl_Obj *merged = Tcl_NewListObj(0, NULL), *old = NotesOf(v), **ev;
    Tcl_Obj *newN, *res, **lv;
    Tcl_Size n, i;

    Tcl_IncrRefCount(merged);
    Tcl_IncrRefCount(old);
    Tcl_ListObjGetElements(NULL, old, &n, &ev);
    for (i = 0; i < n; i++) {
	NoteLeafAdd(merged, NoteLeafOf(ev[i]));
    }
    Tcl_ListObjGetElements(NULL, texts, &n, &ev);
    for (i = 0; i < n; i++) {
	/* {arbre texte} : arbre, le texte écrit avec des groupes ou des
	 * guillemets, relu en syntaxe de notes ; sinon une seule note */
	Tcl_Obj *flag, *txt, *l = NULL, **lv2;
	int tree = 0;
	Tcl_Size nl = 0, k;

	Tcl_ListObjIndex(NULL, ev[i], 0, &flag);
	Tcl_ListObjIndex(NULL, ev[i], 1, &txt);
	Tcl_GetBooleanFromObj(NULL, flag, &tree);
	if (tree && (l = TclAnnotNotesParse(NULL, txt)) != NULL) {
	    Tcl_IncrRefCount(l);
	    Tcl_ListObjGetElements(NULL, l, &nl, &lv2);
	    for (k = 0; k < nl; k++) {
		NoteLeafAdd(merged, lv2[k]);
	    }
	    Tcl_DecrRefCount(l);
	} else {
	    NoteLeafAdd(merged, NoteLeafOf(txt));
	}
    }
    newN = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(newN);
    Tcl_ListObjGetElements(NULL, merged, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_ListObjAppendElement(NULL, newN, TclAnnotNoteLeafText(lv[i]));
    }
    res = ValueWithNotes(interp, v, newN);
    Tcl_DecrRefCount(newN);
    Tcl_DecrRefCount(old);
    Tcl_DecrRefCount(merged);
    return res;
}

/* note set NOTES v, note add NOTES v. */
static int
NoteSetAdd(Tcl_Interp *interp, Tcl_Obj *text, Tcl_Obj *v, int add)
{
    Tcl_Obj *leaves = TclAnnotNotesParse(interp, text), *merged, *newN, **lv;
    Tcl_Size n, i;

    if (leaves == NULL) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(leaves);
    merged = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(merged);
    if (add) {
	Tcl_Obj *old = NotesOf(v), **ov;
	Tcl_Size on;

	Tcl_IncrRefCount(old);
	Tcl_ListObjGetElements(NULL, old, &on, &ov);
	for (i = 0; i < on; i++) {
	    NoteLeafAdd(merged, NoteLeafOf(ov[i]));
	}
	Tcl_DecrRefCount(old);
    }
    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
    for (i = 0; i < n; i++) {
	NoteLeafAdd(merged, lv[i]);
    }
    newN = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(newN);
    Tcl_ListObjGetElements(NULL, merged, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_ListObjAppendElement(NULL, newN, TclAnnotNoteLeafText(lv[i]));
    }
    Tcl_SetObjResult(interp, ValueWithNotes(interp, v, newN));
    Tcl_DecrRefCount(newN);
    Tcl_DecrRefCount(merged);
    Tcl_DecrRefCount(leaves);
    return TCL_OK;
}

/*
 * annotate NOTES VALUE : la forme calculée de {NOTES}$v. Chaque feuille du
 * texte est empilée en attente, comme une annotation écrite sur le mot, pour
 * la commande qui reçoit le mot ; elle expire avec elle. Un texte qui n'est
 * pas un texte de notes (list(2).int) est une seule annotation ; un texte
 * vide est {} (retirer le type). annotated VALUE : annotate [note get $v] $v,
 * les notes de la valeur remises en attente (ôtées comme données).
 */

/* --------------------------------------------------------------------
 * v18i : les notes arborescentes. Les feuilles restent rangées à plat
 * (a.b=v) ; la lecture les regroupe.
 * -------------------------------------------------------------------- */

/* Les feuilles {chemin aValeur valeur} des notes d'une valeur. */
static Tcl_Obj *
LeavesOf(Tcl_Obj *v)
{
    Tcl_Obj *notes = NotesOf(v), **nv, *res = Tcl_NewListObj(0, NULL);
    Tcl_Size n, i;

    Tcl_IncrRefCount(notes);
    Tcl_ListObjGetElements(NULL, notes, &n, &nv);
    for (i = 0; i < n; i++) {
	Tcl_ListObjAppendElement(NULL, res, NoteLeafOf(nv[i]));
    }
    Tcl_DecrRefCount(notes);
    return res;
}

static int
StrSortCmp(const void *a, const void *b)
{
    return strcmp(Tcl_GetString(*(Tcl_Obj *const *) a),
	    Tcl_GetString(*(Tcl_Obj *const *) b));
}

/* Le texte regroupé de feuilles (la forme de te::EcrireNotes) : clés
 * triées, une branche à un enfant a.b, à plusieurs a.(b,c). */
static void
GroupText(Tcl_Obj *leaves, Tcl_Obj *out)
{
    Tcl_Obj **lv, *keys = Tcl_NewListObj(0, NULL), **kv;
    Tcl_Size n, i, nk, k;
    int first = 1;

    Tcl_IncrRefCount(keys);
    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_Obj *path, *k0;
	Tcl_Size m, j;
	int dup = 0;

	Tcl_ListObjIndex(NULL, lv[i], 0, &path);
	Tcl_ListObjIndex(NULL, path, 0, &k0);
	Tcl_ListObjGetElements(NULL, keys, &m, &kv);
	for (j = 0; j < m && !dup; j++) {
	    dup = strcmp(Tcl_GetString(kv[j]), Tcl_GetString(k0)) == 0;
	}
	if (!dup) {
	    Tcl_ListObjAppendElement(NULL, keys, k0);
	}
    }
    Tcl_ListObjGetElements(NULL, keys, &nk, &kv);
    if (nk > 1) {
	Tcl_Obj **sorted = (Tcl_Obj **) Tcl_Alloc(nk * sizeof(Tcl_Obj *));

	memcpy(sorted, kv, nk * sizeof(Tcl_Obj *));
	qsort(sorted, nk, sizeof(Tcl_Obj *), StrSortCmp);
	Tcl_ListObjReplace(NULL, keys, 0, nk, nk, sorted);
	Tcl_Free(sorted);
	Tcl_ListObjGetElements(NULL, keys, &nk, &kv);
    }
    for (k = 0; k < nk; k++) {
	Tcl_Obj *sub = Tcl_NewListObj(0, NULL), *subKeys = Tcl_NewListObj(0, NULL);
	Tcl_Size ns = 0, nsk = 0;

	Tcl_IncrRefCount(sub);
	Tcl_IncrRefCount(subKeys);
	for (i = 0; i < n; i++) {
	    Tcl_Obj *path, *k0, *has, *val, **pv;
	    Tcl_Size pn;

	    Tcl_ListObjIndex(NULL, lv[i], 0, &path);
	    Tcl_ListObjIndex(NULL, path, 0, &k0);
	    if (strcmp(Tcl_GetString(k0), Tcl_GetString(kv[k])) != 0) {
		continue;
	    }
	    Tcl_ListObjIndex(NULL, lv[i], 1, &has);
	    Tcl_ListObjIndex(NULL, lv[i], 2, &val);
	    Tcl_ListObjGetElements(NULL, path, &pn, &pv);
	    if (pn == 1) {
		/* la clé seule (ou clé=valeur) : une feuille à ce niveau */
		if (!first) {
		    Tcl_AppendToObj(out, ",", 1);
		}
		first = 0;
		{
		    Tcl_Obj *lt = TclAnnotNoteLeafText(lv[i]);

		    Tcl_AppendObjToObj(out, lt);
		    TclDiscard(lt);
		}
		continue;
	    } else {
		Tcl_Obj *leaf = Tcl_NewListObj(0, NULL);
		Tcl_Size m, j;
		int dup = 0;
		Tcl_Obj **skv;

		Tcl_ListObjAppendElement(NULL, leaf, Tcl_NewListObj(pn - 1, pv + 1));
		Tcl_ListObjAppendElement(NULL, leaf, has);
		Tcl_ListObjAppendElement(NULL, leaf, val);
		Tcl_ListObjAppendElement(NULL, sub, leaf);
		Tcl_ListObjGetElements(NULL, subKeys, &m, &skv);
		for (j = 0; j < m && !dup; j++) {
		    dup = strcmp(Tcl_GetString(skv[j]), Tcl_GetString(pv[1])) == 0;
		}
		if (!dup) {
		    Tcl_ListObjAppendElement(NULL, subKeys, pv[1]);
		}
	    }
	}
	Tcl_ListObjLength(NULL, sub, &ns);
	Tcl_ListObjLength(NULL, subKeys, &nsk);
	if (ns > 0) {
	    if (!first) {
		Tcl_AppendToObj(out, ",", 1);
	    }
	    first = 0;
	    NoteAppendWord(out, kv[k]);
	    Tcl_AppendToObj(out, nsk == 1 ? "." : ".(", -1);
	    GroupText(sub, out);
	    if (nsk != 1) {
		Tcl_AppendToObj(out, ")", 1);
	    }
	}
	Tcl_DecrRefCount(subKeys);
	Tcl_DecrRefCount(sub);
    }
    Tcl_DecrRefCount(keys);
}

/* Un chemin (texte a.b.c, sans valeur) en liste, ou NULL. */
static Tcl_Obj *
PathOf(Tcl_Interp *interp, Tcl_Obj *text)
{
    Tcl_Obj *l = TclAnnotNotesParse(interp, text), *leaf, *path, *has;
    Tcl_Size n = 0;
    int hv = 0;

    if (l == NULL) {
	return NULL;
    }
    Tcl_IncrRefCount(l);
    Tcl_ListObjLength(NULL, l, &n);
    if (n == 1) {
	Tcl_ListObjIndex(NULL, l, 0, &leaf);
	Tcl_ListObjIndex(NULL, leaf, 1, &has);
	Tcl_GetBooleanFromObj(NULL, has, &hv);
    }
    if (n != 1 || hv) {
	Tcl_DecrRefCount(l);
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("bad note path \"%s\"",
		    Tcl_GetString(text)));
	    Tcl_SetErrorCode(interp, "TCL", "NOTE", "PATH", (char *) NULL);
	}
	return NULL;
    }
    Tcl_ListObjIndex(NULL, leaf, 0, &path);
    Tcl_IncrRefCount(path);
    Tcl_DecrRefCount(l);
    path->refCount--;
    return path;
}

/* v18k : le texte des notes de v, comme note get (compte 0). */
Tcl_Obj *
TclAnnotNotesText(Tcl_Obj *v)
{
    Tcl_Obj *leaves = LeavesOf(v), *out = Tcl_NewObj();

    Tcl_IncrRefCount(leaves);
    GroupText(leaves, out);
    Tcl_DecrRefCount(leaves);
    return out;
}

/* 17 déc. : les feuilles des notes d'une valeur ({chemin a valeur}), pour
 * les fichiers des types (TclMarksStrip lit les adverbes d'un nom). */
Tcl_Obj *
TclNoteLeaves(Tcl_Obj *v)
{
    return LeavesOf(v);
}

/* note get VALUE ?PATH? */
static int
NoteGetCmd(Tcl_Interp *interp, Tcl_Obj *v, Tcl_Obj *pathText)
{
    Tcl_Obj *leaves = LeavesOf(v), *path, **lv, **pv, *sub, *out;
    Tcl_Size n, i, pn;

    Tcl_IncrRefCount(leaves);
    if (pathText == NULL) {
	out = Tcl_NewObj();
	GroupText(leaves, out);
	Tcl_SetObjResult(interp, out);
	Tcl_DecrRefCount(leaves);
	return TCL_OK;
    }
    path = PathOf(interp, pathText);
    if (path == NULL) {
	Tcl_DecrRefCount(leaves);
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(path);
    Tcl_ListObjGetElements(NULL, path, &pn, &pv);
    sub = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(sub);
    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_Obj *lp, **lpv, *has, *val;
	Tcl_Size lpn, k;

	Tcl_ListObjIndex(NULL, lv[i], 0, &lp);
	Tcl_ListObjGetElements(NULL, lp, &lpn, &lpv);
	if (lpn < pn) {
	    continue;
	}
	for (k = 0; k < pn; k++) {
	    if (strcmp(Tcl_GetString(lpv[k]), Tcl_GetString(pv[k])) != 0) {
		break;
	    }
	}
	if (k < pn) {
	    continue;
	}
	Tcl_ListObjIndex(NULL, lv[i], 1, &has);
	Tcl_ListObjIndex(NULL, lv[i], 2, &val);
	if (lpn == pn) {		/* la feuille même : sa valeur */
	    Tcl_SetObjResult(interp, val);
	    Tcl_DecrRefCount(sub);
	    Tcl_DecrRefCount(path);
	    Tcl_DecrRefCount(leaves);
	    return TCL_OK;
	} else {
	    Tcl_Obj *leaf = Tcl_NewListObj(0, NULL);

	    Tcl_ListObjAppendElement(NULL, leaf,
		    Tcl_NewListObj(lpn - pn, lpv + pn));
	    Tcl_ListObjAppendElement(NULL, leaf, has);
	    Tcl_ListObjAppendElement(NULL, leaf, val);
	    Tcl_ListObjAppendElement(NULL, sub, leaf);
	}
    }
    Tcl_ListObjLength(NULL, sub, &n);
    if (n == 0) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("no note \"%s\"",
		Tcl_GetString(pathText)));
	Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "NOTE",
		Tcl_GetString(pathText), (char *) NULL);
	Tcl_DecrRefCount(sub);
	Tcl_DecrRefCount(path);
	Tcl_DecrRefCount(leaves);
	return TCL_ERROR;
    }
    out = Tcl_NewObj();
    GroupText(sub, out);			/* une branche : son sous-arbre */
    Tcl_SetObjResult(interp, out);
    Tcl_DecrRefCount(sub);
    Tcl_DecrRefCount(path);
    Tcl_DecrRefCount(leaves);
    return TCL_OK;
}

/* note dict ?-paths? VALUE : un dict imbriqué (une feuille sans valeur
 * vaut {}), ou, avec -paths, {chemin {valeur}|{}} (la forme de
 * te::LireNotes : sans ambiguïté). */
static int
NoteDictCmd(Tcl_Interp *interp, Tcl_Obj *v, int paths)
{
    Tcl_Obj *leaves = LeavesOf(v), **lv, *d = Tcl_NewDictObj();
    Tcl_Size n, i;

    Tcl_IncrRefCount(leaves);
    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_Obj *path, *has, *val, **pv;
	Tcl_Size pn;
	int hv = 0;

	Tcl_ListObjIndex(NULL, lv[i], 0, &path);
	Tcl_ListObjIndex(NULL, lv[i], 1, &has);
	Tcl_ListObjIndex(NULL, lv[i], 2, &val);
	Tcl_GetBooleanFromObj(NULL, has, &hv);
	if (paths) {
	    Tcl_DictObjPut(NULL, d, path,
		    hv ? Tcl_NewListObj(1, &val) : Tcl_NewObj());
	} else {
	    Tcl_ListObjGetElements(NULL, path, &pn, &pv);
	    if (Tcl_DictObjPutKeyList(NULL, d, pn, pv,
		    hv ? val : Tcl_NewObj()) != TCL_OK) {
		/* une valeur et une branche au même nom : la branche gagne */
	    }
	}
    }
    Tcl_DecrRefCount(leaves);
    Tcl_SetObjResult(interp, d);
    return TCL_OK;
}

/* note merge FROM VALUE : VALUE avec les notes de FROM dessous ; celles de
 * VALUE l'emportent (la dernière gagne). Un héritage écrit. */
static int
NoteMergeCmd(Tcl_Interp *interp, Tcl_Obj *from, Tcl_Obj *v)
{
    Tcl_Obj *a = LeavesOf(from), *b = LeavesOf(v), *merged, **lv, *newN;
    Tcl_Size n, i;

    Tcl_IncrRefCount(a);
    Tcl_IncrRefCount(b);
    merged = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(merged);
    Tcl_ListObjGetElements(NULL, a, &n, &lv);
    for (i = 0; i < n; i++) {
	NoteLeafAdd(merged, lv[i]);
    }
    Tcl_ListObjGetElements(NULL, b, &n, &lv);
    for (i = 0; i < n; i++) {
	NoteLeafAdd(merged, lv[i]);
    }
    newN = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(newN);
    Tcl_ListObjGetElements(NULL, merged, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_ListObjAppendElement(NULL, newN, TclAnnotNoteLeafText(lv[i]));
    }
    Tcl_SetObjResult(interp, ValueWithNotes(interp, v, newN));
    Tcl_DecrRefCount(newN);
    Tcl_DecrRefCount(merged);
    Tcl_DecrRefCount(b);
    Tcl_DecrRefCount(a);
    return TCL_OK;
}

static int
AnnotatePush(Tcl_Interp *interp, Tcl_Obj *v, Tcl_Obj *texts)
{
    Tcl_Obj **tv, *cur = v, *next = NULL;
    Tcl_Size n, i;

    Tcl_ListObjGetElements(NULL, texts, &n, &tv);
    if (n == 1) {
	/* une tête : le mot écrit [annotate X $v] ≡ {X}$v, une enveloppe de
	 * mot qui passe le retour d'appel une fois et va au verbe qui reçoit
	 * ce mot (TIP 1 § 3.8 : rien n'expire) */
	if (TclAnnotateWord(interp, tv[0], v, 0, &next) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (TCL_WORD_P(next)) {
	    TclFreshWord = next;
	}
	Tcl_SetObjResult(interp, next);
	return TCL_OK;
    }
    Tcl_IncrRefCount(cur);
    for (i = 0; i < n; i++) {
	if (TclAnnotateValue(interp, tv[i], cur, &next) != TCL_OK) {
	    Tcl_DecrRefCount(cur);
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(next);
	Tcl_DecrRefCount(cur);
	cur = next;
    }
    Tcl_SetObjResult(interp, cur);
    Tcl_DecrRefCount(cur);
    return TCL_OK;
}

int
TclAnnotatePublicObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *leaves, *texts, **lv;
    Tcl_Size n, i;
    int rc;

    (void) clientData;
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 1, objv, "notes value");
	return TCL_ERROR;
    }
    texts = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(texts);
    leaves = (Tcl_GetCharLength(objv[1]) == 0) ? NULL
	    : TclAnnotNotesParse(NULL, objv[1]);
    if (leaves == NULL) {
	Tcl_ListObjAppendElement(NULL, texts, objv[1]);	/* {}, list(2).int */
    } else {
	Tcl_IncrRefCount(leaves);
	Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
	for (i = 0; i < n; i++) {
	    Tcl_ListObjAppendElement(NULL, texts, TclAnnotNoteLeafText(lv[i]));
	}
	Tcl_DecrRefCount(leaves);
    }
    rc = AnnotatePush(interp, objv[2], texts);
    Tcl_DecrRefCount(texts);
    return rc;
}

int
TclAnnotatedObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *notes, *base, *empty;
    int rc;

    (void) clientData;
    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "value");
	return TCL_ERROR;
    }
    notes = NotesOf(objv[1]);
    Tcl_IncrRefCount(notes);
    empty = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(empty);
    base = ValueWithNotes(interp, objv[1], empty);
    Tcl_IncrRefCount(base);
    rc = AnnotatePush(interp, base, notes);
    Tcl_DecrRefCount(base);
    Tcl_DecrRefCount(empty);
    Tcl_DecrRefCount(notes);
    return rc;
}

/*
 * note get VALUE | note has VALUE NAME | note delete VALUE ?NAME?
 *
 * Les valeurs sont immuables : delete RENVOIE la valeur sans la note (ou
 * sans aucune note), contenu et type résolu inchangés.
 */
int
TclNoteObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    const char *sub;
    Tcl_Obj *norm, *notes, **elv;
    Tcl_Size n, i;
    int rc = TCL_OK;

    (void) clientData;
    if (objc < 3) {
	Tcl_WrongNumArgs(interp, 1, objv,
		"get|has|delete value ?path? | set|add notes value | dict ?-paths? value | merge from value");
	return TCL_ERROR;
    }
    sub = Tcl_GetString(objv[1]);
    if ((strcmp(sub, "set") == 0 || strcmp(sub, "add") == 0) && objc == 4) {
	/* v18h : note set|add NOTES VALUE */
	return NoteSetAdd(interp, objv[2], objv[3], sub[0] == 'a');
    }
    if (strcmp(sub, "get") == 0 && (objc == 3 || objc == 4)) {
	return NoteGetCmd(interp, objv[2], objc == 4 ? objv[3] : NULL);
    }					/* v18i : regroupé, ou un chemin */
    if (strcmp(sub, "dict") == 0 && objc == 3) {
	return NoteDictCmd(interp, objv[2], 0);
    }
    if (strcmp(sub, "dict") == 0 && objc == 4
	    && strcmp(Tcl_GetString(objv[2]), "-paths") == 0) {
	return NoteDictCmd(interp, objv[3], 1);
    }
    if (strcmp(sub, "merge") == 0 && objc == 4) {
	return NoteMergeCmd(interp, objv[2], objv[3]);
    }
    norm = objv[2];
    Tcl_IncrRefCount(norm);
    notes = TclAnnotPendingOfEx(norm, 0, 1);	/* la pile, vue d'un lecteur */
    Tcl_IncrRefCount(notes);
    if (strcmp(sub, "get") == 0 && objc == 3) {
	Tcl_Obj *j = TclAnnotNotesJoined(notes);

	Tcl_SetObjResult(interp, j);
    } else if (strcmp(sub, "has") == 0 && objc == 4) {
	int found = 0;

	if (notes != NULL && Tcl_ListObjGetElements(NULL, notes, &n, &elv)
		== TCL_OK) {
	    for (i = 0; i < n; i++) {
		if (NoteMatches(elv[i], objv[3])) {	/* v18h : un chemin */
		    found = 1;
		    break;
		}
	    }
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(found));
    } else if (strcmp(sub, "delete") == 0 && (objc == 3 || objc == 4)) {
	TclAnnotView ir_[1], *ir = TclAnnotGetView(norm, ir_);
	Tcl_Obj *t, *nl, *newN, *content, *res;

	Tcl_Size pn = 0;

	Tcl_ListObjLength(NULL, notes, &pn);
	if (ir == NULL || pn == 0) {
	    Tcl_SetObjResult(interp, objv[2]);	/* rien à retirer */
	} else {
	    TclAnnotViewTN(ir, &t, &nl);
	    if (t != NULL && !TclAnnotIsTypeRef(t)) {
		t = NULL;			/* texte brut : il est dans la pile */
	    }
	    content = ir->v;
	    newN = Tcl_NewListObj(0, NULL);
	    if (objc == 4) {
		Tcl_ListObjGetElements(NULL, notes, &n, &elv);
		for (i = 0; i < n; i++) {
		    if (!NoteMatches(elv[i], objv[3])) {
			Tcl_ListObjAppendElement(NULL, newN,
				Tcl_DuplicateObj(elv[i]));
		    }
		}
	    }
	    if (t == NULL) {
		Tcl_Size k = 0;

		Tcl_ListObjLength(NULL, newN, &k);
		if (k == 0) {			/* plus rien : valeur ordinaire */
		    res = Tcl_DuplicateObj(content);
		} else {
		    res = TclAnnotMake(Tcl_DuplicateObj(content),
			    TclAnnotStateObj(NULL, newN));
		}
	    } else {
		res = TclAnnotMake(Tcl_DuplicateObj(content),
			TclAnnotStateObj(t, newN));
	    }
	    TclDiscard(newN);
	    if (TclIsAnnotated(res)
		    && TclAnnotNotes(res) != NULL) {
		Tcl_IncrRefCount(res);
		TclAnnotExpire(interp, res);	/* métadonnées (v16m) */
		Tcl_SetObjResult(interp, res);
		Tcl_DecrRefCount(res);
	    } else {
		Tcl_SetObjResult(interp, res);
	    }
	}
    } else {
	Tcl_WrongNumArgs(interp, 1, objv,
		"get|has|delete value ?path? | set|add notes value | dict ?-paths? value | merge from value");
	rc = TCL_ERROR;
    }
    Tcl_DecrRefCount(notes);
    Tcl_DecrRefCount(norm);
    return rc;
}

/* --------------------------------------------------------------------
 * L'API C des annotations (tclAnnot.h, TIP « Annotations »). Les
 * écritures passent par les commandes note et annotate, puis la valeur
 * obtenue remplace la représentation interne de l'objet, SUR PLACE.
 * -------------------------------------------------------------------- */

/* Le texte d'un chemin de clés : a.b."c d" */
static Tcl_Obj *
ApiPathText(Tcl_Size keyc, Tcl_Obj *const keyv[])
{
    Tcl_Obj *res = Tcl_NewObj();
    Tcl_Size i;

    for (i = 0; i < keyc; i++) {
	if (i > 0) {
	    Tcl_AppendToObj(res, ".", 1);
	}
	NoteAppendWord(res, keyv[i]);
    }
    return res;
}

/* Les feuilles de la forêt d'une valeur : chaque note, et le texte brut
 * d'une annotation littérale ({a,b}mot), lus comme des forêts (une note
 * qui ne se lit pas : son texte entier, une feuille). Liste neuve. */
static Tcl_Obj *
ApiLeaves(Tcl_Obj *objPtr)
{
    Tcl_Obj *notes = NotesOf(objPtr), **nv, *res = Tcl_NewListObj(0, NULL);
    Tcl_Size n, i;

    Tcl_IncrRefCount(notes);
    Tcl_ListObjGetElements(NULL, notes, &n, &nv);
    for (i = 0; i < n; i++) {
	Tcl_Obj *l = TclAnnotNotesParse(NULL, nv[i]), **lv;
	Tcl_Size ln, k;

	if (l == NULL) {
	    NoteLeafAdd(res, NoteLeafOf(nv[i]));
	    continue;
	}
	Tcl_IncrRefCount(l);
	Tcl_ListObjGetElements(NULL, l, &ln, &lv);
	for (k = 0; k < ln; k++) {
	    NoteLeafAdd(res, lv[k]);
	}
	Tcl_DecrRefCount(l);
    }
    Tcl_DecrRefCount(notes);
    return res;
}

/* objPtr prend, sur place, la représentation de resPtr (même chaîne). */
static void
ApiTakeValue(Tcl_Obj *objPtr, Tcl_Obj *resPtr)
{
    Tcl_IncrRefCount(resPtr);
    if (resPtr != objPtr) {
	(void) Tcl_GetString(objPtr);
	TclFreeInternalRep(objPtr);
	if (resPtr->typePtr != NULL && resPtr->typePtr->dupIntRepProc != NULL) {
	    resPtr->typePtr->dupIntRepProc(resPtr, objPtr);
	} else if (resPtr->typePtr != NULL) {
	    objPtr->internalRep = resPtr->internalRep;
	    objPtr->typePtr = resPtr->typePtr;
	}
    }
    Tcl_DecrRefCount(resPtr);
}

/* Une commande note/annotate sur une valeur : le résultat (compte 0, tenu
 * par le résultat de l'interprète), ou NULL. */
static Tcl_Obj *
ApiRun(Tcl_Interp *interp, Tcl_ObjCmdProc2 *proc, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    if (proc(NULL, interp, objc, objv) != TCL_OK) {
	return NULL;
    }
    return Tcl_GetObjResult(interp);
}

static void
ApiUnshared(Tcl_Obj *objPtr, const char *fn)
{
    if (Tcl_IsShared(objPtr)) {
	Tcl_Panic("%s called with shared object", fn);
    }
}

int
Tcl_IsAnnotated(Tcl_Obj *objPtr)
{
    Tcl_Obj *notes;
    Tcl_Size n = 0;

    if (!TclIsAnnotated(objPtr)) {
	return 0;
    }
    notes = NotesOf(objPtr);
    Tcl_IncrRefCount(notes);
    Tcl_ListObjLength(NULL, notes, &n);
    Tcl_DecrRefCount(notes);
    return n > 0;
}

int
Tcl_GetAnnotationKind(Tcl_Obj *objPtr)
{
    TclAnnotView v_[1], *v;

    if (!Tcl_IsAnnotated(objPtr)) {
	return TCL_ANNOT_NONE;
    }
    v = TclAnnotGetView(objPtr, v_);
    if (TclAnnotHasFresh(objPtr)
	    || (v->t != NULL && !TclAnnotIsTypeRef(v->t))) {
	return TCL_ANNOT_OPTION;	/* en attente : expire avec la commande */
    }
    return TCL_ANNOT_NOTE;
}

Tcl_Obj *
Tcl_GetAnnotatedValue(Tcl_Obj *objPtr)
{
    /* sans l'annotation : la valeur typée s'il y en a une, sinon le mot nu */
    return (objPtr->typePtr == &tclAnnotatedObjType)
	    ? TCL_ANNOT_V(objPtr) : objPtr;
}

/*
 * Le pendant de Tcl_GetAnnotatedValue : remplacer la valeur sous
 * l'annotation (objet non partagé), l'annotation reste. Une valeur typée
 * donnée remplace la valeur typée ; un mot est validé contre le type de la
 * valeur (setContentProc), refus sinon. Une valeur annotée est refusée.
 */
int
Tcl_SetAnnotatedValue(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Obj *valuePtr)
{
    if (valuePtr->typePtr == &tclAnnotatedObjType) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "the value under an annotation cannot be annotated", -1));
	    Tcl_SetErrorCode(interp, "TCL", "VALUE", "ENVELOPE", (char *) NULL);
	}
	return TCL_ERROR;
    }
    if (objPtr->typePtr == &tclAnnotatedObjType
	    && valuePtr->typePtr == &tclTypedObjType) {
	Tcl_Obj *old = TCL_ANNOT_SLOT(objPtr), *t, *n;

	if (Tcl_IsShared(objPtr)) {
	    Tcl_Panic("%s called with shared object", "Tcl_SetAnnotatedValue");
	}
	TclAnnotSplitT(TCL_ANNOT_S(objPtr), &t, &n);
	if (t == NULL) {		/* Annot(Typé(V)) : des notes dehors */
	    Tcl_IncrRefCount(valuePtr);
	    TCL_ANNOT_IR_SETV(&objPtr->internalRep, valuePtr);
	    Tcl_DecrRefCount(old);
	    TclInvalidateStringRep(objPtr);
	    return TCL_OK;
	}
    }
    return TclEnvelopeSetContent(interp, objPtr, valuePtr);
}

Tcl_Obj *
Tcl_GetAnnotation(Tcl_Obj *objPtr)
{
    Tcl_Obj *leaves, *out;

    if (!Tcl_IsAnnotated(objPtr)) {
	return NULL;
    }
    leaves = ApiLeaves(objPtr);
    out = Tcl_NewObj();
    Tcl_IncrRefCount(leaves);
    GroupText(leaves, out);
    Tcl_DecrRefCount(leaves);
    return out;
}

int
Tcl_AnnotationHas(Tcl_Obj *objPtr, Tcl_Size keyc, Tcl_Obj *const keyv[])
{
    Tcl_Obj *leaves = ApiLeaves(objPtr), **lv;
    Tcl_Size n, i, k;
    int found = 0;

    Tcl_IncrRefCount(leaves);
    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
    for (i = 0; i < n && !found; i++) {
	Tcl_Obj *path, **pv;
	Tcl_Size pn;

	Tcl_ListObjIndex(NULL, lv[i], 0, &path);
	Tcl_ListObjGetElements(NULL, path, &pn, &pv);
	if (pn < keyc) {
	    continue;
	}
	for (k = 0; k < keyc; k++) {
	    if (strcmp(Tcl_GetString(pv[k]), Tcl_GetString(keyv[k])) != 0) {
		break;
	    }
	}
	found = (k == keyc);
    }
    Tcl_DecrRefCount(leaves);
    return found;
}

int
Tcl_AnnotationGet(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size keyc,
	Tcl_Obj *const keyv[], Tcl_Obj **resultPtr)
{
    Tcl_Obj *path = ApiPathText(keyc, keyv);
    int rc;

    Tcl_IncrRefCount(path);
    rc = NoteGetCmd(interp, objPtr, keyc > 0 ? path : NULL);
    Tcl_DecrRefCount(path);
    if (rc == TCL_OK) {
	*resultPtr = Tcl_GetObjResult(interp);
    }
    return rc;
}

int
Tcl_AnnotationGetLeaves(Tcl_Interp *interp, Tcl_Obj *objPtr,
	Tcl_Obj **leavesPtr)
{
    (void) interp;
    *leavesPtr = ApiLeaves(objPtr);	/* {chemin aValeur valeur} ... */
    return TCL_OK;
}

int
Tcl_GetAnnotationFromObj(Tcl_Interp *interp, Tcl_Obj *objPtr,
	const char *const *tablePtr, const char *msg, int flags,
	int *indexPtr)
{
    Tcl_Obj *leaves = ApiLeaves(objPtr), **lv, *root = NULL;
    Tcl_Size n, i;
    int rc;

    Tcl_IncrRefCount(leaves);
    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_Obj *path, *first;

	Tcl_ListObjIndex(NULL, lv[i], 0, &path);
	Tcl_ListObjIndex(NULL, path, 0, &first);
	if (root == NULL) {
	    root = first;
	} else if (strcmp(Tcl_GetString(root), Tcl_GetString(first)) != 0) {
	    root = NULL;		/* plusieurs racines */
	    break;
	}
    }
    if (root == NULL) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    n == 0 ? "no annotation on \"%s\""
		    : "more than one annotation on \"%s\"",
		    Tcl_GetString(objPtr)));
	    Tcl_SetErrorCode(interp, "TCL", "ANNOT", "OPTION", (char *) NULL);
	}
	Tcl_DecrRefCount(leaves);
	return TCL_ERROR;
    }
    rc = Tcl_GetIndexFromObj(interp, root, tablePtr, msg, flags, indexPtr);
    Tcl_DecrRefCount(leaves);
    return rc;
}

Tcl_Obj *
Tcl_NewAnnotatedObj(Tcl_Interp *interp, Tcl_Obj *valuePtr,
	Tcl_Obj *forestPtr, int kind)
{
    Tcl_Obj *empty = Tcl_NewListObj(0, NULL), *base, *res, *objv[3];

    Tcl_IncrRefCount(empty);
    base = ValueWithNotes(interp, valuePtr, empty);	/* sans annotation */
    Tcl_DecrRefCount(empty);
    if (forestPtr == NULL || Tcl_GetCharLength(forestPtr) == 0) {
	return base;
    }
    Tcl_IncrRefCount(base);
    objv[0] = Tcl_NewStringObj(kind == TCL_ANNOT_OPTION ? "annotate" : "note",
	    -1);
    Tcl_IncrRefCount(objv[0]);
    if (kind == TCL_ANNOT_OPTION) {
	objv[1] = forestPtr;
	objv[2] = base;
	res = ApiRun(interp, TclAnnotatePublicObjCmd, 3, objv);
    } else {
	Tcl_Obj *nv[4];

	nv[0] = objv[0];
	nv[1] = Tcl_NewStringObj("set", -1);
	nv[2] = forestPtr;
	nv[3] = base;
	Tcl_IncrRefCount(nv[1]);
	res = ApiRun(interp, TclNoteObjCmd, 4, nv);
	Tcl_DecrRefCount(nv[1]);
    }
    if (res != NULL) {
	Tcl_IncrRefCount(res);
	Tcl_ResetResult(interp);
	res->refCount--;		/* rendu avec un compte 0 */
    }
    Tcl_DecrRefCount(objv[0]);
    Tcl_DecrRefCount(base);
    return res;
}

int
Tcl_SetAnnotation(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Obj *forestPtr,
	int kind)
{
    Tcl_Obj *res;

    ApiUnshared(objPtr, "Tcl_SetAnnotation");
    res = Tcl_NewAnnotatedObj(interp, objPtr, forestPtr, kind);
    if (res == NULL) {
	return TCL_ERROR;
    }
    ApiTakeValue(objPtr, res);
    return TCL_OK;
}

/* note SUB ARG objPtr (ou note SUB objPtr ARG), résultat pris sur place. */
static int
ApiNote(Tcl_Interp *interp, Tcl_Obj *objPtr, const char *sub, Tcl_Obj *arg,
	int argFirst)
{
    Tcl_Obj *nv[4], *res;
    Tcl_Size nc = 3;

    nv[0] = Tcl_NewStringObj("note", -1);
    nv[1] = Tcl_NewStringObj(sub, -1);
    Tcl_IncrRefCount(nv[0]);
    Tcl_IncrRefCount(nv[1]);
    if (arg == NULL) {
	nv[2] = objPtr;
    } else if (argFirst) {
	nv[2] = arg;
	nv[3] = objPtr;
	nc = 4;
    } else {
	nv[2] = objPtr;
	nv[3] = arg;
	nc = 4;
    }
    res = ApiRun(interp, TclNoteObjCmd, nc, nv);
    if (res != NULL) {
	Tcl_IncrRefCount(res);
	Tcl_ResetResult(interp);
	ApiTakeValue(objPtr, res);
	Tcl_DecrRefCount(res);
    }
    Tcl_DecrRefCount(nv[1]);
    Tcl_DecrRefCount(nv[0]);
    return res != NULL ? TCL_OK : TCL_ERROR;
}

int
Tcl_LappendAnnotation(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Obj *forestPtr)
{
    ApiUnshared(objPtr, "Tcl_LappendAnnotation");
    return ApiNote(interp, objPtr, "add", forestPtr, 1);
}

int
Tcl_AnnotationPut(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size keyc,
	Tcl_Obj *const keyv[], Tcl_Obj *valuePtr)
{
    Tcl_Obj *leaf = ApiPathText(keyc, keyv);
    int rc;

    ApiUnshared(objPtr, "Tcl_AnnotationPut");
    if (valuePtr != NULL) {
	Tcl_AppendToObj(leaf, "=", 1);
	NoteAppendWord(leaf, valuePtr);
    }
    Tcl_IncrRefCount(leaf);
    rc = ApiNote(interp, objPtr, "add", leaf, 1);
    Tcl_DecrRefCount(leaf);
    return rc;
}

int
Tcl_AnnotationRemove(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size keyc,
	Tcl_Obj *const keyv[])
{
    Tcl_Obj *path = ApiPathText(keyc, keyv);
    int rc;

    ApiUnshared(objPtr, "Tcl_AnnotationRemove");
    Tcl_IncrRefCount(path);
    rc = ApiNote(interp, objPtr, "delete", keyc > 0 ? path : NULL, 0);
    Tcl_DecrRefCount(path);
    return rc;
}

int
Tcl_AnnotationMerge(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Obj *parentPtr)
{
    ApiUnshared(objPtr, "Tcl_AnnotationMerge");
    return ApiNote(interp, objPtr, "merge", parentPtr, 1);
}
