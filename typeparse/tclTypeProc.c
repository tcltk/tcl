/*
 * tclTypeProc.c --
 *
 *	Les procédures typées : signatures (arguments produits, options,
 *	variadiques, défauts calculés), dépliage, liaison des arguments,
 *	retour typé, « type proc » et « type call ». TIP « Procédures typées ».
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypesInt.h"
#include "tclCompile.h"
#include "tclTomMath.h"
#include <ctype.h>
#include <stddef.h>
#include <math.h>
#include "tclTypesLocal.h"
#include "tclAnnotInt.h"

static Tcl_Obj *TypeTextObj(const TclType *tp, int top);
static Tcl_Obj *SigRecord(Tcl_Interp *interp, Proc *procPtr, int call,
			    Tcl_Obj *pairs);
/* --------------------------------------------------------------------
 * v16p : procédures typées.
 *
 *   proc {pt}decale {{pt}p; {double}dx ?= 0; {double}dy ?= 0} {...}
 *
 * La liste d'arguments est un type produit : chaque champ devient une
 * variable locale qui porte son contrat ; un défaut (?= v, ?= [cmd]) rend le
 * champ facultatif ; à l'appel, des arguments positionnels puis des
 * étiquettes ({dy:}3) ; un dernier champ {list.T}args reçoit le reste ; un
 * champ {var.T}n lie n à la variable de l'appelant (upvar automatique), dont
 * la valeur courante est vérifiée. L'annotation du nom donne le type de
 * retour : le résultat est casté au retour normal ; une étiquette ({/v})
 * choisit la variante d'une somme ; {T}$x sur un return n'est qu'une note
 * locale, qui expire avec la procédure.
 *
 * v16q : options et drapeaux. Un champ dont le nom commence par « - » est
 * une option, donnée au début de l'appel (jusqu'au premier mot qui n'est pas
 * une option, ou « -- ») ; la variable locale perd le « - » ; un préfixe
 * unique suffit (-dec pour -decreasing).
 *   {flag}-decreasing           drapeau : la locale vaut 1 ou 0
 *   {int}-index ?= -1           option à valeur : -index 2
 *   {"ascii", "dictionary", {string}command}-mode ?= ascii
 *                               options exclusives (une somme) : -ascii,
 *                               -dictionary, -command cmd (ou -mode ascii) ;
 *                               la locale mode reçoit le nom de la variante,
 *                               la locale command sa valeur ; une variante
 *                               produit {{string}cmd; {int}-depth ?= 1}command
 *                               prend ses champs sans « - » à la suite de
 *                               l'option, et ses champs « -x » sont des
 *                               options qui dépendent d'elle
 *   {triopts}-o                 un groupe : les champs du produit triopts
 *                               sont les options (-decreasing, -index...),
 *                               la locale o est une valeur de triopts
 * -------------------------------------------------------------------- */

static Tcl_Obj *
TypeTextObj(const TclType *tp, int top)
{
    Tcl_DString ds;
    Tcl_Obj *o;

    Tcl_DStringInit(&ds);
    TclTypeDefText(tp, top, &ds);
    o = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
    Tcl_IncrRefCount(o);
    return o;
}

/*
 * v17c : type canonic ?-notes? VALEUR, type parse TEXTE.
 *
 * La forme canonique d'une valeur typée : {T}contenu, ou {T{ }n1,n2}contenu
 * avec ses notes dans une section (un ensemble : triées, sans doublon,
 * séparées par des virgules ; une note qui ne s'y relit pas telle quelle
 * est citée). T est le texte du type (son nom s'il est nommé, sans
 * la variante : une somme étiquetée la porte dans son contenu, une union la
 * lit dans le sien). Le contenu est le texte canonique, reconstruit selon
 * le type (listes, dicts, produits, sommes) et mis en forme d'un élément de
 * liste. Une valeur seulement notée s'écrit {{ }notes}contenu. Avec -type
 * -notes : T{ }notes, sans le contenu. type parse relit {…}contenu.
 */

/*
 * v17e : type meta VALEUR. La variante du méta-type (une énumération
 * "bare", "typed", "noted", "typednoted" : type variant la lit), notée de
 * ce qu'on sait du type : le type résolu d'une valeur typée ; pour une
 * valeur nue, sa représentation (le nom de son Tcl_ObjType, tel qu'il est :
 * int, list, dict, bytearray, cmdName...), aucune pour une chaîne pure.
 * La représentation est celle du moment, dans ce Tcl.
 */
int
TclTypeMetaCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    static const char metaDef[] =
	    "\"bare\", \"typed\", \"noted\", \"typednoted\"";
    TclType *mt, *vt = NULL;
    TclMeta m;
    Tcl_Obj *v, *res, *note = NULL;
    int variant;

    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "value");
	return TCL_ERROR;
    }
    v = objv[2];
    m = TclAnnotMeta(v);
    mt = TclTypeParse(interp, metaDef, (Tcl_Size) strlen(metaDef));
    if (mt == NULL) {
	return TCL_ERROR;
    }
    variant = (m == TCL_META_BARE) ? 0 : (m == TCL_META_TYPED) ? 1
	    : (m == TCL_META_NOTED) ? 2 : 3;
    {
	Tcl_Obj *mn = Tcl_NewStringObj(TclMetaName(m), TCL_AUTO_LENGTH);

	Tcl_IncrRefCount(mn);		/* (TclNewAnnotated la copie) */
	res = TclNewAnnotated(interp, mt, variant, mn);
	Tcl_DecrRefCount(mn);
    }
    if (res == NULL) {
	return TCL_ERROR;
    }
    if (TclAnnotInfo(v, NULL, &vt, NULL, NULL) == 1 && vt != NULL) {
	note = TypeTextObj(vt, 0);	/* compte 1 */
    } else if (m == TCL_META_BARE && v->typePtr != NULL) {
	note = Tcl_NewStringObj(v->typePtr->name, TCL_AUTO_LENGTH);
	Tcl_IncrRefCount(note);
    }
    if (note != NULL) {
	Tcl_Obj *w = TclAnnotAddNote(res, note);

	Tcl_DecrRefCount(note);
	TclDiscard(res);
	res = w;
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

/* Le texte canonique du contenu v selon tp (compte 0, ou v lui-même).
 * flags : TCL_CANON_* (v18k : DEEP, les éléments écrivent leurs notes et,
 * sous any, leur type ; TYPE, les étiquettes des variantes). */
static Tcl_Obj *CanonElem(const TclType *et, Tcl_Obj *e, int depth,
	int flags);

static Tcl_Obj *
CanonContent(const TclType *tp, int variant, Tcl_Obj *v, int depth,
	int flags)
{
    Tcl_Size n, i;
    Tcl_Obj **ev, *res, *e;
    int ev0Variant = -1, ownVariant = 0;

    if (TclIsAnnotated(v)) {
	TclType *et = NULL;

	if (TclAnnotInfo(v, NULL, &et, &ev0Variant, NULL) != 1 || et == NULL
		|| tp == NULL || TclTypeSumRoot(et) != TclTypeSumRoot(tp)) {
	    ev0Variant = -1;		/* (v18e : S/v compte comme S) */
	}
	v = TCL_ANNOT_CONTENT(v);
    }
    if (tp == NULL || depth > 64 || TclTypeIsAny(tp)) {
	return v;
    }
    switch (tp->kind) {
    case TCLT_LIST:
    case TCLT_DICT:
	if (tp->binDyn != NULL || TclIsCompact(v)
		|| Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK) {
	    return v;			/* les cases s'écrivent déjà canoniques */
	}
	res = Tcl_NewListObj(n, NULL);
	for (i = 0; i < n; i++) {
	    if (tp->kind == TCLT_DICT && (i % 2) == 0) {
		e = ev[i];
		if (TclIsAnnotated(e)) {
		    e = TCL_ANNOT_CONTENT(e);
		}
	    } else {
		e = CanonElem(tp->elem, ev[i], depth + 1, flags);
	    }
	    Tcl_ListObjAppendElement(NULL, res, e);
	}
	return res;
    case TCLT_PRODUCT:
	if (TclIsCompact(v)
		|| Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK
		|| n != tp->nfields) {
	    return v;
	}
	res = Tcl_NewListObj(n, NULL);
	for (i = 0; i < n; i++) {
	    e = CanonElem(tp->fields[i].type, ev[i], depth + 1, flags);
	    Tcl_ListObjAppendElement(NULL, res, e);
	}
	return res;
    case TCLT_SUM:
	if (tp->binTag != NULL) {
	    return v;
	}
	if (TclSumTagged(tp)) {
	    Tcl_Obj *payload = NULL, *pair[2];

	    variant = TclSumDecode(tp, v, &payload);
	    if (variant < 0 || variant >= (int) tp->nfields
		    || tp->fields[variant].type == NULL || payload == NULL
		    || Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK
		    || n != 2) {
		return v;		/* un littéral : lui-même */
	    }
	    e = CanonContent(tp->fields[variant].type, -1, payload, depth + 1,
		    flags);
	    pair[0] = ev[0];
	    pair[1] = e;
	    return Tcl_NewListObj(2, pair);
	}
	ownVariant = (ev0Variant >= 0);
	if (variant < 0 && ev0Variant >= 0) {
	    variant = ev0Variant;	/* l'élément garde sa variante */
	}
	if (variant < 0) {
	    TclTypeValidate(NULL, tp, v, -1, &variant);
	}
	if (variant >= 0 && variant < (int) tp->nfields
		&& tp->fields[variant].type == NULL && ownVariant && depth > 1
		&& tp->fields[variant].literal != NULL
		&& (flags & TCL_CANON_TYPE)) {
	    /* v18e : un littéral dans une charge, sa variante gardée :
	     * {/none}none (la chaîne d'étiquettes du niveau au-dessus le
	     * reprend : {/m/none}none) ; un littéral qui n'est pas un nom
	     * reste sa valeur */
	    const char *lt = Tcl_GetString(tp->fields[variant].literal), *q;

	    for (q = lt; *q != '\0' && TclTypeIsNameChar(*q); q++) {
	    }
	    if (*q == '\0' && q > lt) {
		Tcl_Obj *one = Tcl_NewListObj(1, &v), *lab;

		Tcl_IncrRefCount(one);
		lab = Tcl_ObjPrintf("{/%s}%s", lt, Tcl_GetString(one));
		Tcl_DecrRefCount(one);
		return lab;
	    }
	}
	if (variant < 0 || variant >= (int) tp->nfields
		|| tp->fields[variant].type == NULL) {
	    return v;
	}
	e = CanonContent(tp->fields[variant].type, -1, v, depth + 1, flags);
	if (depth > 0 && tp->fields[variant].name != NULL
		&& (flags & TCL_CANON_TYPE)) {
	    /* v17z : dans une structure, l'étiquette quand la chaîne ne dit
	     * pas la variante : {s:}5 */
	    int dv = -1;

	    TclType *pt = NULL;
	    int nested = (TclAnnotInfo(v, NULL, &pt, NULL, NULL) == 1
		    && pt != NULL && pt->kind == TCLT_SUM)
		    || (ownVariant && depth > 1);	/* dans une charge */

	    Tcl_IncrRefCount(e);
	    /* v18e : une charge qui est elle-même une valeur d'une somme
	     * (sa variante gardée) s'écrit toujours avec sa chaîne
	     * d'étiquettes ; une étiquette dans e aussi */
	    if (nested || (Tcl_GetString(e)[0] == '{'
		    && Tcl_GetString(e)[1] == '/')
		    || TclTypeValidate(NULL, tp, e, -1, &dv) != TCL_OK
		    || dv != variant) {
		Tcl_Obj *one = Tcl_NewListObj(1, &e), *lab;
		const char *et = Tcl_GetString(e), *cl;

		Tcl_IncrRefCount(one);
		if (et[0] == '{' && et[1] == '/' && (cl = strchr(et, '}'))
			!= NULL && memchr(et + 1, '{', cl - et - 1) == NULL) {
		    /* v18e : la charge, elle-même étiquetée ({/celsius}1.0) :
		     * une chaîne d'étiquettes, {/some/celsius}1.0 */
		    lab = Tcl_ObjPrintf("{/%s%.*s",
			    Tcl_GetString(tp->fields[variant].name),
			    (int) (cl - et - 1), et + 1);
		    Tcl_AppendToObj(lab, cl, -1);
		} else
		lab = Tcl_ObjPrintf("{/%s}%s",
			Tcl_GetString(tp->fields[variant].name),
			Tcl_GetString(one));
		Tcl_DecrRefCount(one);
		Tcl_DecrRefCount(e);
		return lab;
	    }
	    e->refCount--;		/* (rendu sans référence) */
	}
	return e;
    case TCLT_INT:
    case TCLT_DOUBLE:
	e = TclTypeNormalizeContent((TclType *) tp, v);
	return (e != NULL) ? e : v;	/* un élément seulement noté */
    default:
	return v;
    }
}

static void
CanonNote(const char *s, Tcl_DString *ds)
{
    /* 6 décembre : les notes s'écrivent dans leur syntaxe (section
     * {T{ }notes}) ; une note qui ne s'y relit pas telle quelle est citée */
    Tcl_Obj *so = Tcl_NewStringObj(s, TCL_AUTO_LENGTH), *lv, *one;
    Tcl_Size n = 0;
    int same = 0;
    const char *p;

    Tcl_IncrRefCount(so);
    lv = TclAnnotNotesParse(NULL, so);
    if (lv != NULL) {
	Tcl_IncrRefCount(lv);
	if (Tcl_ListObjLength(NULL, lv, &n) == TCL_OK && n == 1
		&& Tcl_ListObjIndex(NULL, lv, 0, &one) == TCL_OK) {
	    Tcl_Obj *lt = TclAnnotNoteLeafText(one);

	    Tcl_IncrRefCount(lt);
	    same = (strcmp(Tcl_GetString(lt), s) == 0);
	    Tcl_DecrRefCount(lt);
	}
	Tcl_DecrRefCount(lv);
    }
    Tcl_DecrRefCount(so);
    if (same) {
	Tcl_DStringAppend(ds, s, TCL_AUTO_LENGTH);
	return;
    }
    Tcl_DStringAppend(ds, "\"", 1);
    for (p = s; *p; p++) {
	if (*p == '"' || *p == '\\') {
	    Tcl_DStringAppend(ds, "\\", 1);
	}
	Tcl_DStringAppend(ds, p, 1);
    }
    Tcl_DStringAppend(ds, "\"", 1);
}

static int
CanonNoteCmp(const void *a, const void *b)
{
    return strcmp(Tcl_GetString(*(Tcl_Obj *const *) a),
	    Tcl_GetString(*(Tcl_Obj *const *) b));
}

/*
 * v18k : les notes de val en texte canonique (triées, sans doublon, codées
 * %XX), ajoutées à ds ; rend leur nombre.
 */
static Tcl_Size
AppendCanonNotes(Tcl_Interp *interp, Tcl_Obj *val, Tcl_DString *ds)
{
    Tcl_Obj *notes = TclAnnotNoteList(interp, val), **nv, **sorted;
    Tcl_Size nn = 0, i, k = 0;

    Tcl_IncrRefCount(notes);
    Tcl_ListObjGetElements(NULL, notes, &nn, &nv);
    if (nn > 0) {
	sorted = (Tcl_Obj **) Tcl_Alloc(nn * sizeof(Tcl_Obj *));
	memcpy(sorted, nv, nn * sizeof(Tcl_Obj *));
	qsort(sorted, nn, sizeof(Tcl_Obj *), CanonNoteCmp);
	for (i = 0; i < nn; i++) {
	    if (i > 0 && strcmp(Tcl_GetString(sorted[i]),
		    Tcl_GetString(sorted[i - 1])) == 0) {
		continue;		/* un ensemble */
	    }
	    if (k++ > 0) {
		Tcl_DStringAppend(ds, ",", 1);
	    }
	    CanonNote(Tcl_GetString(sorted[i]), ds);
	}
	Tcl_Free(sorted);
    }
    Tcl_DecrRefCount(notes);
    return k;
}

/*
 * v18k : un texte de la forme d'un préfixe d'élément : {P}reste, P sans
 * accolade, reste collé (ni vide ni blanc). Une liste valide n'a jamais
 * cette forme (une accolade fermante y est suivie d'un blanc) ; un
 * scalaire, si : il est écrit {}texte (échappé). *closePtr : la '}'.
 */
static int
CanonPrefixForm(const char *t, const char **closePtr)
{
    const char *c;

    if (t[0] != '{') {
	return 0;
    }
    {
	int depth = 0;		/* 6 décembre : {T{ }notes} a des accolades */

	for (c = t + 1; *c != '\0' && (*c != '}' || depth > 0); c++) {
	    if (*c == '\\') {
		return 0;
	    } else if (*c == '{') {
		depth++;
	    } else if (*c == '}') {
		depth--;
	    }
	}
    }
    if (*c != '}' || c[1] == '\0' || isspace((unsigned char) c[1])) {
	return 0;
    }
    if (closePtr != NULL) {
	*closePtr = c;
    }
    return 1;
}

/* v18k : ajoute à ds le texte t comme UN élément de liste. */
static void
AppendListWord(Tcl_DString *ds, const char *t)
{
    Tcl_Obj *one = Tcl_NewStringObj(t, TCL_AUTO_LENGTH);
    Tcl_Obj *l = Tcl_NewListObj(1, &one);

    Tcl_IncrRefCount(l);
    Tcl_DStringAppend(ds, Tcl_GetString(l), TCL_AUTO_LENGTH);
    Tcl_DecrRefCount(l);
}

/*
 * v18k : le texte canonique de l'élément e d'une structure dont les
 * éléments sont de type et. Sans DEEP : son contenu (comme avant). Avec
 * DEEP : ce que la structure ne dit pas, en préfixe : ses notes
 * ({(n)}5), son propre type sous any ({mm}3, {{mm}(n)}3), les notes d'une
 * variante étiquetée ({{/celsius}(n)}1.0) ; un scalaire qui aurait la forme d'un
 * préfixe s'écrit {}texte. Compte 0, ou e lui-même.
 */
static Tcl_Obj *
CanonElem(const TclType *et, Tcl_Obj *e, int depth, int flags)
{
    TclType *own = NULL, *eff;
    int ownVar = -1, isLabel;
    Tcl_Obj *s, *res;
    Tcl_DString nd, ds;
    Tcl_Size nn = 0;
    const char *st;

    if (!(flags & TCL_CANON_DEEP)) {
	return CanonContent(et, -1, e, depth, flags);
    }
    Tcl_DStringInit(&nd);
    if (TclIsAnnotated(e)) {
	TclType *t = NULL;
	int k = TclAnnotInfo(e, NULL, &t, &ownVar, NULL);

	if ((flags & TCL_CANON_TYPE) && k == 1 && t != NULL
		&& (et == NULL || TclTypeIsAny(et)) && !TclTypeIsAny(t)) {
	    own = t;
	}
	if (flags & TCL_CANON_NOTES) {
	    nn = AppendCanonNotes(NULL, e, &nd);
	}
    }
    eff = (own != NULL) ? own : (TclType *) et;
    s = CanonContent(eff, (own != NULL) ? ownVar : -1, e, depth, flags);
    Tcl_IncrRefCount(s);
    st = Tcl_GetString(s);
    isLabel = (eff != NULL && eff->kind == TCLT_SUM && st[0] == '{'
	    && st[1] == '/' && CanonPrefixForm(st, NULL));
    Tcl_DStringInit(&ds);
    if (!isLabel && CanonPrefixForm(st, NULL)) {
	/* un scalaire qui se lirait comme un préfixe : {}texte */
	Tcl_DStringAppend(&ds, "{}", 2);
	AppendListWord(&ds, st);
	Tcl_DecrRefCount(s);
	s = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
	Tcl_IncrRefCount(s);
	Tcl_DStringSetLength(&ds, 0);
	st = Tcl_GetString(s);
    }
    if (own == NULL && nn == 0) {
	Tcl_DStringFree(&ds);
	Tcl_DStringFree(&nd);
	s->refCount--;			/* (rendu sans référence) */
	return s;
    }
    if (isLabel && own == NULL) {
	/* {/celsius}1.0 noté : {{/celsius}(n)}1.0 */
	const char *c = strchr(st, '}');

	Tcl_DStringAppend(&ds, "{", 1);
	Tcl_DStringAppend(&ds, st, c - st + 1);
	Tcl_DStringAppend(&ds, "(", 1);
	Tcl_DStringAppend(&ds, Tcl_DStringValue(&nd), Tcl_DStringLength(&nd));
	Tcl_DStringAppend(&ds, ")", 1);
	Tcl_DStringAppend(&ds, c, TCL_AUTO_LENGTH);
    } else {
	Tcl_DStringAppend(&ds, "{", 1);
	if (own != NULL) {
	    Tcl_Obj *tt = TypeTextObj(own, 0);

	    if (nn > 0) {
		Tcl_DStringAppend(&ds, "{", 1);
	    }
	    Tcl_DStringAppend(&ds, Tcl_GetString(tt), TCL_AUTO_LENGTH);
	    if (nn > 0) {
		Tcl_DStringAppend(&ds, "}", 1);
	    }
	    Tcl_DecrRefCount(tt);
	}
	if (nn > 0) {
	    Tcl_DStringAppend(&ds, "(", 1);
	    Tcl_DStringAppend(&ds, Tcl_DStringValue(&nd),
		    Tcl_DStringLength(&nd));
	    Tcl_DStringAppend(&ds, ")", 1);
	}
	Tcl_DStringAppend(&ds, "}", 1);
	AppendListWord(&ds, st);
    }
    res = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
    Tcl_DStringFree(&nd);
    Tcl_DecrRefCount(s);
    return res;
}

/*
 * v18k (API) : le texte canonique de v selon flags (TCL_CANON_*). VALUE
 * seul : la chaîne ordinaire ; sans VALUE : le préfixe seul (TYPE : le
 * type, NOTES : les notes, les deux : T{ }N) ; avec VALUE et TYPE ou NOTES :
 * {T{ }N}contenu, DEEP : aussi les éléments. Compte 0 ; NULL : erreur.
 */
static Tcl_Obj *CanonList(Tcl_Interp *interp, Tcl_Obj *val, int flags);

Tcl_Obj *
TclTypeCanonicObj(Tcl_Interp *interp, Tcl_Obj *val, int flags)
{
    int variant = -1, kind;
    Tcl_Obj *content = NULL, *tt, *c, *res;
    TclType *tp = NULL;
    Tcl_Size nn, pos0;
    Tcl_DString ds, nd;
    int wantT = (flags & TCL_CANON_TYPE) != 0;
    int wantN = (flags & TCL_CANON_NOTES) != 0;
    int wantV = (flags & TCL_CANON_VALUE) != 0;

    if (flags & TCL_CANON_LIST) {
	return CanonList(interp, val, flags);
    }
    if (TclIsAnnotated(val)) {
	/* le mot reçu est réglé d'abord : type canonic {int@a}$x (v17f) */
	Tcl_Obj *sv = NULL;

	if (TclAnnotSettle(interp, val, NULL, TCLA_SETTLE_CAST, &sv)
		!= TCL_OK) {
	    return NULL;
	}
	val = sv;
    }
    Tcl_IncrRefCount(val);
    if (wantV && !wantT && !wantN) {
	/* la valeur seule : la chaîne ordinaire, à toute profondeur */
	res = Tcl_NewStringObj(Tcl_GetString(val), TCL_AUTO_LENGTH);
	Tcl_DecrRefCount(val);
	return res;
    }
    kind = TclAnnotInfo(val, &content, &tp, &variant, NULL);
    if ((kind != 1 || tp == NULL) && (flags & TCL_CANON_DEEP)) {
	/* v18k : une liste sans type dont des éléments sont annotés (list
	 * {{ }a}1 2) s'écrit {list} : sinon ses éléments perdraient leurs
	 * notes (une valeur nue est sa chaîne) */
	Tcl_Obj *c0 = TclIsAnnotated(val) ? TCL_ANNOT_CONTENT(val) : val, **ev;
	Tcl_Size n0, i0;

	if (!TclIsCompact(c0) && TclHasInternalRep(c0, &tclListType)
		&& TclListObjGetElements(NULL, c0, &n0, &ev) == TCL_OK) {
	    for (i0 = 0; i0 < n0 && !TclIsAnnotated(ev[i0]); i0++) {
	    }
	    if (i0 < n0) {
		tp = TclTypeParse(interp, "list", 4);
		kind = 1;
		content = c0;
		variant = -1;
	    }
	}
    }
    Tcl_DStringInit(&nd);
    nn = wantN ? AppendCanonNotes(interp, val, &nd) : 0;
    if ((kind != 1 || tp == NULL) && nn == 0) {
	/* v17e : une valeur nue, {bare}texte (type parse la relit nue) */
	Tcl_DStringFree(&nd);
	content = TclIsAnnotated(val) ? TCL_ANNOT_CONTENT(val) : val;
	if (!wantV) {
	    res = wantT ? Tcl_NewStringObj("bare", 4) : Tcl_NewObj();
	} else {
	    Tcl_DStringInit(&ds);
	    Tcl_DStringAppend(&ds, wantT ? "{bare}" : "{}", TCL_AUTO_LENGTH);
	    AppendListWord(&ds, Tcl_GetString(content));
	    res = Tcl_NewStringObj(Tcl_DStringValue(&ds),
		    Tcl_DStringLength(&ds));
	    Tcl_DStringFree(&ds);
	}
	Tcl_DecrRefCount(val);
	return res;
    }
    if (kind != 1 || tp == NULL) {
	tp = NULL;
	content = TclIsAnnotated(val) ? TCL_ANNOT_CONTENT(val) : val;
    }
    Tcl_DStringInit(&ds);
    if (wantV) {
	Tcl_DStringAppend(&ds, "{", 1);
    }
    pos0 = Tcl_DStringLength(&ds);
    if (tp != NULL && !wantT && wantV && (flags & TCL_CANON_DEEP)
	    && (tp->kind == TCLT_LIST || tp->kind == TCLT_DICT
	    || tp->kind == TCLT_PRODUCT)) {
	/* v18k : sans les types, une structure s'écrit {list} ou {dict}
	 * (connus de tous) : ses éléments préfixés restent lisibles */
	Tcl_DStringAppend(&ds, tp->kind == TCLT_DICT ? "dict" : "list", 4);
    }
    if (tp != NULL && wantT) {
	Tcl_Obj *chain = Tcl_NewObj();

	tt = TypeTextObj(tp, 0);
	Tcl_DStringAppend(&ds, Tcl_GetString(tt), TCL_AUTO_LENGTH);
	Tcl_DecrRefCount(tt);
	Tcl_IncrRefCount(chain);
	if (tp->kind == TCLT_SUM && variant >= 0 && variant < tp->nfields) {
	    /* v18b : la charge garde sa variante (mesure/some/celsius) : la
	     * chaîne ne la dit pas, le texte du type l'écrit */
	    TclAppendPayloadChain(chain, tp, variant, content);
	}
	if (Tcl_GetCharLength(chain) > 0) {
	    if (tp->variantOf == NULL) {
		Tcl_DStringAppend(&ds, "/", 1);
		TclTypeAppendMemberName(&ds, TclTypeMemberName(tp, variant));
	    }
	    Tcl_DStringAppend(&ds, Tcl_GetString(chain), TCL_AUTO_LENGTH);
	} else if (tp->kind == TCLT_SUM && !TclSumTagged(tp)
		&& tp->binTag == NULL
		&& tp->variantOf == NULL
		&& variant >= 0 && variant < tp->nfields
		&& tp->fields[variant].name != NULL
		&& tp->fields[variant].type != NULL) {
	    /* v17z : la variante, quand la chaîne ne la dit pas : {S/s}5 */
	    int dv = -1;
	    Tcl_Obj *cc = CanonContent(tp, variant, content, 0, flags);

	    Tcl_IncrRefCount(cc);
	    if (TclTypeValidate(NULL, tp, cc, -1, &dv) != TCL_OK
		    || dv != variant) {
		Tcl_DStringAppend(&ds, "/", 1);
		Tcl_DStringAppend(&ds, Tcl_GetString(
			tp->fields[variant].name), TCL_AUTO_LENGTH);
	    }
	    Tcl_DecrRefCount(cc);
	}
	Tcl_DecrRefCount(chain);
    }
    if (nn > 0) {
	/* 13 décembre : {T}(notes), ou (notes) sans type */
	if (wantT || wantV) {
	    Tcl_Size p1 = Tcl_DStringLength(&ds);

	    if (p1 > pos0) {
		Tcl_DString tmp;

		Tcl_DStringInit(&tmp);
		Tcl_DStringAppend(&tmp, Tcl_DStringValue(&ds) + pos0,
			p1 - pos0);
		Tcl_DStringSetLength(&ds, pos0);
		Tcl_DStringAppend(&ds, "{", 1);
		Tcl_DStringAppend(&ds, Tcl_DStringValue(&tmp),
			Tcl_DStringLength(&tmp));
		Tcl_DStringAppend(&ds, "}", 1);
		Tcl_DStringFree(&tmp);
	    }
	    Tcl_DStringAppend(&ds, "(", 1);
	}
	Tcl_DStringAppend(&ds, Tcl_DStringValue(&nd), Tcl_DStringLength(&nd));
	if (wantT || wantV) {
	    Tcl_DStringAppend(&ds, ")", 1);
	}
    }
    Tcl_DStringFree(&nd);
    if (wantV) {
	Tcl_DStringAppend(&ds, "}", 1);
	/* (sans TYPE : les étiquettes et les types des éléments sont
	 * omis, leurs notes restent) */
	c = CanonContent(tp, variant, content, 0, flags);
	Tcl_IncrRefCount(c);
	AppendListWord(&ds, Tcl_GetString(c));
	Tcl_DecrRefCount(c);
    }
    res = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
    Tcl_DecrRefCount(val);
    return res;
}

static int TypeParseCore(Tcl_Interp *interp, Tcl_Obj *textObj,
	TclType *ctx, int flags, int depth0);

/*
 * v18k : le texte canonique {P}mot coupé : *prefix (P), *word (le mot, sa
 * citation de liste retirée). 0 : pas de cette forme.
 */
static int
CanonSplitTop(const char *text, Tcl_Size len, Tcl_Obj **prefixPtr,
	Tcl_Obj **wordPtr)
{
    Tcl_Size i, close = -1, nc;
    int depth = 0;
    Tcl_Obj *rest, **cv;

    if (len < 2 || text[0] != '{') {
	return 0;
    }
    for (i = 0; i < len; i++) {
	if (text[i] == '\\' && i + 1 < len) {
	    i++;
	} else if (text[i] == '{') {
	    depth++;
	} else if (text[i] == '}' && --depth == 0) {
	    close = i;
	    break;
	}
    }
    if (close < 0) {
	return 0;
    }
    rest = Tcl_NewStringObj(text + close + 1, len - close - 1);
    Tcl_IncrRefCount(rest);
    if (Tcl_ListObjGetElements(NULL, rest, &nc, &cv) != TCL_OK || nc != 1) {
	Tcl_DecrRefCount(rest);
	return 0;
    }
    *wordPtr = Tcl_DuplicateObj(cv[0]);
    Tcl_DecrRefCount(rest);
    *prefixPtr = Tcl_NewStringObj(text + 1, close - 1);
    return 1;
}

/* v18k : la liste des parties demandées, dans l'ordre type notes valeur. */
static Tcl_Obj *
PartsList(int flags, Tcl_Obj *t, Tcl_Obj *n, Tcl_Obj *v)
{
    Tcl_Obj *res = Tcl_NewListObj(0, NULL);

    if (!(flags & (TCL_CANON_TYPE | TCL_CANON_NOTES | TCL_CANON_VALUE))) {
	flags |= TCL_CANON_TYPE | TCL_CANON_NOTES | TCL_CANON_VALUE;
    }
    Tcl_IncrRefCount(t);
    Tcl_IncrRefCount(n);
    Tcl_IncrRefCount(v);
    if (flags & TCL_CANON_TYPE) {
	Tcl_ListObjAppendElement(NULL, res, t);
    }
    if (flags & TCL_CANON_NOTES) {
	Tcl_ListObjAppendElement(NULL, res, n);
    }
    if (flags & TCL_CANON_VALUE) {
	Tcl_ListObjAppendElement(NULL, res, v);
    }
    Tcl_DecrRefCount(t);
    Tcl_DecrRefCount(n);
    Tcl_DecrRefCount(v);
    return res;
}

/*
 * v18k : type canonic -list : {type notes valeur}. Le type : son texte
 * (vide pour une valeur nue) ; les notes : la forme de note get ; la
 * valeur : la chaîne ordinaire (avec DEEP : le contenu canonique, les
 * éléments préfixés).
 */
static Tcl_Obj *
CanonList(Tcl_Interp *interp, Tcl_Obj *val, int flags)
{
    Tcl_Obj *t, *n, *v, *full, *pre = NULL, *word = NULL, *res;
    const char *ts;
    TclType *tp = NULL;

    if (TclIsAnnotated(val)) {
	Tcl_Obj *sv = NULL;

	if (TclAnnotSettle(interp, val, NULL, TCLA_SETTLE_CAST, &sv)
		!= TCL_OK) {
	    return NULL;
	}
	val = sv;
    }
    Tcl_IncrRefCount(val);
    t = TclTypeCanonicObj(interp, val, TCL_CANON_TYPE);
    if (t == NULL) {
	Tcl_DecrRefCount(val);
	return NULL;
    }
    ts = Tcl_GetString(t);
    if (strcmp(ts, "bare") == 0 && (TclAnnotInfo(val, NULL, &tp, NULL,
	    NULL) != 1 || tp == NULL)) {
	Tcl_BounceRefCount(t);
	t = Tcl_NewObj();
    }
    n = TclAnnotNotesText(val);
    if (flags & TCL_CANON_DEEP) {
	full = TclTypeCanonicObj(interp, val, TCL_CANON_ALL);
	if (full == NULL) {
	    Tcl_BounceRefCount(t);
	    Tcl_BounceRefCount(n);
	    Tcl_DecrRefCount(val);
	    return NULL;
	}
	Tcl_IncrRefCount(full);
	if (CanonSplitTop(Tcl_GetString(full), full->length, &pre, &word)) {
	    Tcl_BounceRefCount(pre);
	    v = word;
	} else {
	    v = Tcl_NewStringObj(Tcl_GetString(val), TCL_AUTO_LENGTH);
	}
	Tcl_DecrRefCount(full);
    } else {
	v = Tcl_NewStringObj(Tcl_GetString(val), TCL_AUTO_LENGTH);
    }
    res = PartsList(flags, t, n, v);
    Tcl_DecrRefCount(val);
    return res;
}

/*
 * v18k : type parse -list : un texte canonique coupé en {type notes
 * valeur}, par la syntaxe seule (le type peut être inconnu). Le type : le
 * texte écrit (vide pour {bare} ou {}) ; les notes : la forme de note get ;
 * la valeur : la chaîne ordinaire (avec DEEP : le contenu tel qu'écrit).
 */
static int
ParseList(Tcl_Interp *interp, Tcl_Obj *text, int flags, Tcl_Obj **resPtr)
{
    Tcl_Size len;
    const char *s = Tcl_GetStringFromObj(text, &len), *ps, *at;
    Tcl_Obj *pre, *word, *t, *n, *v, *probe, *nv;
    Tcl_DString ds;

    if (!CanonSplitTop(s, len, &pre, &word)) {
	ERR(interp, "PARSE", "type parse: \"%s\" is not {TYPE}content, "
		"{{TYPE}(notes)}content or {(notes)}content", s);
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(pre);
    Tcl_IncrRefCount(word);
    ps = Tcl_GetString(pre);
    at = NULL;
    {
	Tcl_Size hs = 0, hl, pl = (Tcl_Size) strlen(ps);
	Tcl_Obj *sn = NULL;

	if (TclAnnotSections(NULL, ps, pl, &hs, &hl, &sn) == 1) {
	    t = Tcl_NewStringObj(ps + hs, hl);	/* {{T}(notes)} */
	    if (sn != NULL) {
		at = Tcl_GetString(sn);
		Tcl_IncrRefCount(sn);
		ps = at;
	    }
	} else {
	    t = Tcl_NewStringObj(ps, TCL_AUTO_LENGTH);
	}
	nv = sn;
    }
    if (strcmp(Tcl_GetString(t), "bare") == 0) {
	Tcl_BounceRefCount(t);
	t = Tcl_NewObj();
    }
    if (at != NULL) {
	/* les notes, décodées par le lecteur commun : {(notes)}{} */
	Tcl_DStringInit(&ds);
	Tcl_DStringAppend(&ds, "{(", 2);
	Tcl_DStringAppend(&ds, at, TCL_AUTO_LENGTH);
	Tcl_DStringAppend(&ds, ")}{}", 4);
	Tcl_DecrRefCount(nv);
	probe = Tcl_NewStringObj(Tcl_DStringValue(&ds),
		Tcl_DStringLength(&ds));
	Tcl_DStringFree(&ds);
	Tcl_IncrRefCount(probe);
	if (TypeParseCore(interp, probe, NULL, TCL_CANON_NOTES
		| TCL_CANON_VALUE, 0) != TCL_OK) {
	    Tcl_DecrRefCount(probe);
	    Tcl_BounceRefCount(t);
	    Tcl_DecrRefCount(pre);
	    Tcl_DecrRefCount(word);
	    return TCL_ERROR;
	}
	Tcl_DecrRefCount(probe);
	nv = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(nv);
	Tcl_ResetResult(interp);
	n = TclAnnotNotesText(nv);
	Tcl_DecrRefCount(nv);
    } else {
	n = Tcl_NewObj();
    }
    if (flags & TCL_CANON_DEEP) {
	v = word;
	Tcl_IncrRefCount(v);
    } else if (TclTypeParseCanonic(interp, text, 0, &v) == TCL_OK) {
	Tcl_IncrRefCount(v);		/* la chaîne ordinaire (sans types :
					 * jamais d'erreur de type) */
    } else {
	Tcl_ResetResult(interp);
	v = word;
	Tcl_IncrRefCount(v);
    }
    *resPtr = PartsList(flags, t, n, v);
    Tcl_DecrRefCount(v);
    Tcl_DecrRefCount(pre);
    Tcl_DecrRefCount(word);
    return TCL_OK;
}

/* v18k : -type -notes -value -deep ; rien : tout, en profondeur. */
static int
CanonFlagsFrom(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[],
	const char *cmd, int *flagsPtr)
{
    static const char *const opts[] = {
	"-deep", "-list", "-notes", "-type", "-value", NULL
    };
    static const int bits[] = {
	TCL_CANON_DEEP, TCL_CANON_LIST, TCL_CANON_NOTES, TCL_CANON_TYPE,
	TCL_CANON_VALUE
    };
    Tcl_Size i;
    int flags = 0, idx;

    for (i = 2; i < objc - 1; i++) {
	if (Tcl_GetIndexFromObj(interp, objv[i], opts, "option", 0, &idx)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
	flags |= bits[idx];
    }
    if (objc < 3) {
	Tcl_WrongNumArgs(interp, 2, objv, cmd);
	return TCL_ERROR;
    }
    /* -list seul : les trois parties, sans DEEP (la valeur ordinaire) */
    *flagsPtr = (flags == TCL_CANON_LIST) ? (flags | TCL_CANON_TYPE
	    | TCL_CANON_NOTES | TCL_CANON_VALUE)
	    : (flags == 0) ? TCL_CANON_ALL : flags;
    return TCL_OK;
}

int
TclTypeCanonicCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    int flags;
    Tcl_Obj *res;

    if (CanonFlagsFrom(interp, objc, objv,
	    "?-type? ?-notes? ?-value? ?-deep? ?-list? value", &flags) != TCL_OK) {
	return TCL_ERROR;
    }
    res = TclTypeCanonicObj(interp, objv[objc - 1], flags);
    if (res == NULL) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}


/*
 * v17z : type parse relit les étiquettes que type canonic écrit dans une
 * structure ({s:}5, élément d'une list.S) : l'élément devient une valeur
 * annotée de sa variante. Rend un objet neuf, ou NULL si rien ne change.
 */
static Tcl_Obj *ParseElem(Tcl_Interp *interp, TclType *et, Tcl_Obj *ev,
	int depth, int *errPtr, int flags);

static Tcl_Obj *
ParseLabels(Tcl_Interp *interp, TclType *tp, Tcl_Obj *v, int depth,
	int *errPtr, int flags)
{
    Tcl_Size n, i;
    Tcl_Obj **ev, *res = NULL, *e;

    if (tp == NULL || depth > 64 || *errPtr) {
	return NULL;
    }
    switch (tp->kind) {
    case TCLT_LIST:
    case TCLT_DICT:
    case TCLT_PRODUCT:
	if (tp->binDyn != NULL
		|| Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK
		|| (tp->kind == TCLT_PRODUCT && n != tp->nfields)) {
	    return NULL;
	}
	for (i = 0; i < n; i++) {
	    TclType *et = (tp->kind == TCLT_PRODUCT) ? tp->fields[i].type
		    : (tp->kind == TCLT_DICT && (i % 2) == 0) ? NULL : tp->elem;

	    e = (tp->kind == TCLT_DICT && (i % 2) == 0)
		    ? NULL		/* une clé reste son texte */
		    : ParseElem(interp, et, ev[i], depth + 1, errPtr, flags);
	    if (*errPtr) {
		if (res != NULL) {
		    TclDiscard(res);
		}
		return NULL;
	    }
	    if (e != NULL && res == NULL) {
		res = Tcl_NewListObj(n, ev);
	    }
	    if (e != NULL) {
		Tcl_ListObjReplace(NULL, res, i, 1, 1, &e);
	    }
	}
	return res;
    case TCLT_SUM: {
	const char *t = Tcl_GetString(v), *c;
	Tcl_Size idx;
	Tcl_Obj *pl, **pv, *inner;
	Tcl_Size np;

	if (tp->binTag != NULL || t[0] != '{' || t[1] != '/'
		|| (c = strchr(t, '}')) == NULL
		|| (strchr(t + 1, '{') != NULL && strchr(t + 1, '{') < c)) {
	    return NULL;
	}
	{
	    /* {/v}charge (v18a) ; {/v/w}charge (v18e) : la suite de la chaîne
	     * étiquette la charge, relue dans le type de la variante */
	    const char *sl = (const char *) memchr(t + 2, '/', c - t - 2);
	    Tcl_Obj *nm = Tcl_NewStringObj(t + 2, (sl != NULL ? sl : c) - t
		    - 2);

	    Tcl_IncrRefCount(nm);
	    idx = TclTypeFieldIndex(tp, Tcl_GetString(nm));
	    if (idx < 0) {
		idx = TclTypeSumLiteralIndex(tp, nm);
	    }
	    Tcl_DecrRefCount(nm);
	    if (sl != NULL && idx >= 0 && tp->fields[idx].type != NULL) {
		Tcl_Obj *one, *rest;

		pl = Tcl_NewStringObj(c + 1, TCL_AUTO_LENGTH);
		Tcl_IncrRefCount(pl);
		if (Tcl_ListObjGetElements(NULL, pl, &np, &pv) != TCL_OK
			|| np != 1) {
		    Tcl_DecrRefCount(pl);
		    return NULL;
		}
		one = Tcl_NewListObj(1, pv);
		Tcl_IncrRefCount(one);
		rest = Tcl_ObjPrintf("{%.*s}%s", (int) (c - sl), sl,
			Tcl_GetString(one));
		Tcl_DecrRefCount(one);
		Tcl_DecrRefCount(pl);
		Tcl_IncrRefCount(rest);
		e = ParseLabels(interp, tp->fields[idx].type, rest, depth + 1,
			errPtr, flags);
		Tcl_DecrRefCount(rest);
		if (e == NULL || *errPtr) {
		    if (e != NULL) {
			Tcl_BounceRefCount(e);
		    }
		    if (!*errPtr) {
			ERR(interp, "PARSE", "type parse: bad label chain in "
				"\"%s\"", t);
			*errPtr = 1;
		    }
		    return NULL;
		}
		inner = e;
		Tcl_IncrRefCount(inner);
		goto haveInner;
	    }
	}
	if (idx < 0) {
	    return NULL;
	}
	pl = Tcl_NewStringObj(c + 1, TCL_AUTO_LENGTH);
	Tcl_IncrRefCount(pl);
	if (Tcl_ListObjGetElements(NULL, pl, &np, &pv) != TCL_OK
		|| np != 1) {
	    Tcl_DecrRefCount(pl);
	    return NULL;
	}
	inner = Tcl_DuplicateObj(pv[0]);
	Tcl_DecrRefCount(pl);
	Tcl_IncrRefCount(inner);
	if (tp->fields[idx].type != NULL) {
	    e = ParseLabels(interp, tp->fields[idx].type, inner, depth + 1,
		    errPtr, flags);
	    if (e != NULL) {
		Tcl_DecrRefCount(inner);
		inner = e;
		Tcl_IncrRefCount(inner);
	    }
	}
      haveInner:
	if (*errPtr || TclTypeComplete(interp, tp, inner, (int) idx, NULL)
		!= TCL_OK) {
	    *errPtr = 1;
	    Tcl_DecrRefCount(inner);
	    return NULL;
	}
	res = TclNewAnnotated(interp, tp, (int) idx, inner);
	Tcl_DecrRefCount(inner);
	return res;
    }
    default:
	return NULL;
    }
}

static int TypeParseCore(Tcl_Interp *interp, Tcl_Obj *textObj,
	TclType *ctx, int flags, int depth0);

/*
 * v18k : un élément d'une structure, écrit par CanonElem : {{T}(n)}x,
 * {(n)}x, {{/v}(n)}x, {}texte (un scalaire échappé), ou sans préfixe. Rend un objet
 * neuf (compte 0), ou NULL si l'élément reste tel quel.
 */
static Tcl_Obj *
ParseElem(Tcl_Interp *interp, TclType *et, Tcl_Obj *ev, int depth,
	int *errPtr, int flags)
{
    const char *t = Tcl_GetString(ev), *c;
    Tcl_Obj *txt, *res;

    if (*errPtr) {
	return NULL;
    }
    if (!(flags & TCL_CANON_DEEP) || !CanonPrefixForm(t, &c)) {
	return ParseLabels(interp, et, ev, depth, errPtr, flags);
    }
    if (c == t + 1) {
	/* {}texte : un scalaire, tel quel */
	Tcl_Obj *rest = Tcl_NewStringObj(c + 1, TCL_AUTO_LENGTH), **pv;
	Tcl_Size np;

	Tcl_IncrRefCount(rest);
	if (Tcl_ListObjGetElements(NULL, rest, &np, &pv) != TCL_OK
		|| np != 1) {
	    Tcl_DecrRefCount(rest);
	    return NULL;
	}
	res = Tcl_DuplicateObj(pv[0]);
	Tcl_DecrRefCount(rest);
	return res;
    }
    if (t[1] == '/') {
	return ParseLabels(interp, et, ev, depth, errPtr, flags);
    }
    if (t[1] == '{' && t[2] == '/') {
	Tcl_DString ds, in;
	Tcl_Size hs, hl;
	Tcl_Obj *sn = NULL;

	if (TclAnnotSections(NULL, t + 1, c - t - 1, &hs, &hl, &sn) != 1
		|| sn == NULL) {
	    TclDiscard(sn);
	    return ParseLabels(interp, et, ev, depth, errPtr, flags);
	}
	/* {{/v}(n)}x : les notes {(n)} d'une valeur {/v}x */
	Tcl_IncrRefCount(sn);
	Tcl_DStringInit(&ds);
	Tcl_DStringInit(&in);
	Tcl_DStringAppend(&ds, "{(", 2);
	Tcl_DStringAppend(&ds, Tcl_GetString(sn), TCL_AUTO_LENGTH);
	Tcl_DStringAppend(&ds, ")}", 2);
	Tcl_DecrRefCount(sn);
	Tcl_DStringAppend(&in, "{", 1);
	Tcl_DStringAppend(&in, t + 1 + hs, hl);
	Tcl_DStringAppend(&in, c, TCL_AUTO_LENGTH);
	AppendListWord(&ds, Tcl_DStringValue(&in));
	txt = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
	Tcl_DStringFree(&ds);
	Tcl_DStringFree(&in);
    } else {
	txt = ev;
    }
    Tcl_IncrRefCount(txt);
    if (TypeParseCore(interp, txt, et, flags, depth) != TCL_OK) {
	Tcl_DecrRefCount(txt);
	*errPtr = 1;
	return NULL;
    }
    Tcl_DecrRefCount(txt);
    res = Tcl_GetObjResult(interp);
    Tcl_IncrRefCount(res);
    Tcl_ResetResult(interp);
    res->refCount--;			/* (rendu sans référence) */
    return res;
}

/*
 * v18k : v sans ses types (keepT 0) ou sans ses notes (keepN 0), à toute
 * profondeur (les éléments d'une liste relue). Objet neuf, ou v.
 */
static Tcl_Obj *
StripDeep(Tcl_Interp *interp, Tcl_Obj *v, int keepT, int keepN, int depth)
{
    Tcl_Obj *content = TclIsAnnotated(v) ? TCL_ANNOT_CONTENT(v) : v;
    Tcl_Obj *c2 = content, **ev, *nl = NULL, *res;
    Tcl_Size n, i;
    TclType *tp = NULL;
    int variant = -1;

    if (depth < 64 && !TclIsCompact(content)
	    && TclHasInternalRep(content, &tclListType)
	    && TclListObjGetElements(NULL, content, &n, &ev) == TCL_OK) {
	for (i = 0; i < n; i++) {
	    Tcl_Obj *e = StripDeep(interp, ev[i], keepT, keepN, depth + 1);

	    if (e != ev[i]) {
		if (nl == NULL) {
		    nl = Tcl_NewListObj(n, ev);
		}
		Tcl_ListObjReplace(NULL, nl, i, 1, 1, &e);
	    }
	}
	if (nl != NULL) {
	    c2 = nl;
	}
    }
    if (!TclIsAnnotated(v)) {
	return c2;
    }
    if (keepT && TclAnnotInfo(v, NULL, &tp, &variant, NULL) == 1
	    && tp != NULL) {
	if (c2 == content && keepN) {
	    return v;
	}
	Tcl_IncrRefCount(c2);
	res = TclNewAnnotated(interp, tp, variant, c2);
	Tcl_DecrRefCount(c2);
	if (res == NULL) {
	    Tcl_ResetResult(interp);
	    return v;
	}
	return keepN ? TclAnnotCarryNotes(v, res) : res;
    }
    return keepN ? TclAnnotCarryNotes(v, c2) : c2;
}

/*
 * v18k (API) : relit un texte canonique. flags : ce que la valeur rendue
 * garde (TCL_CANON_TYPE, TCL_CANON_NOTES ; ni l'un ni l'autre : la chaîne
 * ordinaire). Sans TYPE, un type inconnu n'est pas une erreur. Les notes
 * lues sont des données (v18h). *resPtr : compte 0.
 */
int
TclTypeParseCanonic(Tcl_Interp *interp, Tcl_Obj *text, int flags,
	Tcl_Obj **resPtr)
{
    Tcl_Obj *res, *r;
    int keepT = (flags & TCL_CANON_TYPE) != 0;
    int keepN = (flags & TCL_CANON_NOTES) != 0;

    if (flags & TCL_CANON_LIST) {
	return ParseList(interp, text, flags, resPtr);
    }
    flags |= TCL_CANON_DEEP | TCL_CANON_VALUE;
    if (TypeParseCore(interp, text, NULL, flags, 0) != TCL_OK) {
	return TCL_ERROR;
    }
    res = Tcl_GetObjResult(interp);
    Tcl_IncrRefCount(res);
    Tcl_ResetResult(interp);
    if (TclAnnotHasFresh(res)) {
	/* v18h : les notes lues dans un texte sont des données */
	TclAnnotExpire(interp, res);
    }
    if (!keepT && !keepN) {
	r = Tcl_NewStringObj(Tcl_GetString(res), TCL_AUTO_LENGTH);
    } else if (keepT && keepN) {
	r = res;
    } else {
	r = StripDeep(interp, res, keepT, keepN, 0);
    }
    Tcl_IncrRefCount(r);
    Tcl_DecrRefCount(res);
    r->refCount--;
    *resPtr = r;
    return TCL_OK;
}

int
TclTypeParseCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    int flags;
    Tcl_Obj *res;

    if (CanonFlagsFrom(interp, objc, objv,
	    "?-type? ?-notes? ?-value? ?-deep? ?-list? text", &flags) != TCL_OK) {
	return TCL_ERROR;
    }
    if (TclTypeParseCanonic(interp, objv[objc - 1], flags, &res)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

/*
 * Le texte {T{ }notes}contenu (ou {{ }notes}, {}) : résultat dans interp.
 * v18k : ctx, le type des éléments de la structure qui le contient (un
 * élément {{ }n}5 d'une list.mm : son contenu relu en mm, sans type posé) ;
 * flags : sans TCL_CANON_TYPE, un type inconnu n'est pas une erreur (le
 * contenu est relu nu).
 */
#define SECT_RELEASE() \
    do { if (sectNotes != NULL) { Tcl_DecrRefCount(sectNotes); } } while (0)
static int
TypeParseCore(Tcl_Interp *interp, Tcl_Obj *textObj, TclType *ctx, int flags,
	int depth0)
{
    Tcl_Size len, i, close = -1, at = -1, nc, tEnd, hl, hs = 0, tStart = 1;
    const char *text;
    int depth = 0, rc;
    Tcl_Obj *rest, **cv, *val, *pushed, *res = NULL, *hold = NULL;
    Tcl_Obj *noteTexts = NULL, *sectNotes = NULL;

    text = Tcl_GetStringFromObj(textObj, &len);
    if (len < 2 || text[0] != '{') {
	goto bad;
    }
    for (i = 0; i < len; i++) {
	if (text[i] == '\\' && i + 1 < len) {
	    i++;
	} else if (text[i] == '{') {
	    depth++;
	} else if (text[i] == '}' && --depth == 0) {
	    close = i;
	    break;
	}
    }
    if (close < 0) {
	goto bad;
    }
    /* 13 décembre : {{T}(notes)}contenu, {(notes)}contenu */
    tEnd = close;
    switch (TclAnnotSections(interp, text + 1, close - 1, &hs, &hl, &sectNotes)) {
    case -1:
	SECT_RELEASE(); return TCL_ERROR;
    case 1:
	tStart = 1 + hs;
	tEnd = tStart + hl;
	if (sectNotes != NULL) {
	    Tcl_IncrRefCount(sectNotes);
	    at = tEnd;			/* il y a des notes */
	}
	break;
    }
    rest = Tcl_NewStringObj(text + close + 1, len - close - 1);
    Tcl_IncrRefCount(rest);
    if (Tcl_ListObjGetElements(NULL, rest, &nc, &cv) != TCL_OK || nc != 1) {
	Tcl_DecrRefCount(rest);
	goto bad;
    }
    val = Tcl_DuplicateObj(cv[0]);	/* le contenu, sans le type */
    Tcl_DecrRefCount(rest);
    pushed = val;
    if (tEnd > tStart) {
	/* le type d'abord : il doit exister, et le contenu y entrer */
	Tcl_Size tl = tEnd - tStart;
	Tcl_Obj *typed = NULL, *lv;
	TclType *ptp = NULL;
	int perr = 0, pvar = -1;

	{
	    /* v17z : {S/v}charge, la variante d'une somme (v18b : un type de
	     * variante) */
	    Tcl_InterpState ist = Tcl_SaveInterpState(interp, TCL_OK);
	    TclType *st = TclTypeParse(interp, text + tStart, tl);

	    Tcl_RestoreInterpState(interp, ist);
	    if (st != NULL && st->variantOf != NULL) {
		ptp = st;
		pvar = (int) st->variantIdx;
	    }
	}
	if (ptp == NULL && !(flags & TCL_CANON_TYPE)) {
	    /* v18k : sans les types, un type inconnu laisse le contenu nu */
	    Tcl_InterpState ist = Tcl_SaveInterpState(interp, TCL_OK);

	    ptp = TclTypeParse(interp, text + tStart, tl);
	    Tcl_RestoreInterpState(interp, ist);
	    if (ptp == NULL) {
		goto untyped;
	    }
	}
	if (ptp == NULL && (ptp = TclTypeParse(interp, text + tStart, tl)) == NULL) {
	    Tcl_BounceRefCount(val);
	    SECT_RELEASE(); return TCL_ERROR;
	}
	if (pvar >= 0 && ptp->fields[pvar].type != NULL) {
	    lv = ParseLabels(interp, ptp->fields[pvar].type, val, 1, &perr,
		    flags);
	    if (perr) {
		Tcl_BounceRefCount(val);
		SECT_RELEASE(); return TCL_ERROR;
	    }
	    if (lv != NULL) {
		Tcl_BounceRefCount(val);
		val = lv;
	    }
	    Tcl_IncrRefCount(val);
	    if (TclTypeComplete(interp, ptp, val, pvar, NULL) != TCL_OK) {
		Tcl_DecrRefCount(val);
		SECT_RELEASE(); return TCL_ERROR;
	    }
	    typed = TclNewAnnotated(interp, ptp, pvar, val);
	    Tcl_DecrRefCount(val);
	    Tcl_IncrRefCount(typed);
	    pushed = typed;
	    if (at < 0) {
		Tcl_SetObjResult(interp, typed);
		Tcl_DecrRefCount(typed);
		return TCL_OK;
	    }
	    hold = typed;
	    goto notes;
	}
	lv = ParseLabels(interp, ptp, val, depth0, &perr, flags);	/* v17z */
	if (perr) {
	    Tcl_BounceRefCount(val);
	    SECT_RELEASE(); return TCL_ERROR;
	}
	if (lv != NULL) {
	    Tcl_BounceRefCount(val);
	    val = lv;
	}
	Tcl_IncrRefCount(val);
	{
	    Tcl_Obj *tx = Tcl_NewStringObj(text + tStart, tl);

	    Tcl_IncrRefCount(tx);
	    pushed = TclAnnotPush(val, tx);
	    Tcl_IncrRefCount(pushed);
	    Tcl_DecrRefCount(tx);
	}
	rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &typed);
	if (rc == TCL_OK) {
	    Tcl_IncrRefCount(typed);
	}
	Tcl_DecrRefCount(pushed);
	Tcl_DecrRefCount(val);
	if (rc != TCL_OK) {
	    SECT_RELEASE(); return rc;
	}
	pushed = typed;
	if (at < 0) {
	    Tcl_SetObjResult(interp, typed);
	    Tcl_DecrRefCount(typed);
	    return TCL_OK;
	}
	hold = typed;			/* les notes s'empilent dessus */
    } else if (depth0 > 0 && (flags & TCL_CANON_DEEP)) {
	/* v18k : {(n)}contenu dans une structure : relu dans le type des
	 * éléments (ses propres éléments préfixés ; {}texte, un scalaire
	 * échappé), le type n'est pas posé */
	int perr = 0;
	Tcl_Obj *lv;

	/* (ParseElem peut prendre et rendre une référence à val : val doit
	 * en avoir une, sinon elle serait libérée là) */
	Tcl_IncrRefCount(val);
	lv = ParseElem(interp, ctx, val, depth0, &perr, flags);
	if (perr) {
	    Tcl_DecrRefCount(val);
	    SECT_RELEASE(); return TCL_ERROR;
	}
	if (lv != NULL) {
	    Tcl_DecrRefCount(val);
	    val = lv;
	} else {
	    val->refCount--;		/* rendue sans référence */
	}
	pushed = val;
    }
    if (0) {
      untyped:
	pushed = val;
    }
  notes:
    if (at >= 0) {
	/* les notes de la section, lues en syntaxe de notes */
	Tcl_Obj *pair[2];

	Tcl_IncrRefCount(pushed);	/* (une référence à nous, v17z) */
	pair[0] = Tcl_NewBooleanObj(1);
	pair[1] = sectNotes;
	noteTexts = Tcl_NewListObj(1, NULL);
	Tcl_ListObjAppendElement(NULL, noteTexts, Tcl_NewListObj(2, pair));
	Tcl_IncrRefCount(noteTexts);
	Tcl_DecrRefCount(sectNotes);
	sectNotes = NULL;
	/* v18k : les notes du texte sont des données (src=capteur n'est pas
	 * un type à résoudre) : posées comme note add, jamais en attente */
	res = TclAnnotAddNotes(interp, pushed, noteTexts);
	Tcl_DecrRefCount(noteTexts);
	Tcl_SetObjResult(interp, res);
	Tcl_DecrRefCount(pushed);
	if (hold != NULL) {
	    Tcl_DecrRefCount(hold);
	}
	return TCL_OK;
    } else {
	Tcl_IncrRefCount(pushed);
    }
    rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &res);
    if (rc == TCL_OK) {
	/* v18h : les notes lues dans le texte sont des données : expirées,
	 * jamais une annotation fraîche pour le constructeur suivant */
	if (res != pushed && res->refCount == 0) {
	    TclAnnotExpire(interp, res);
	}
	Tcl_SetObjResult(interp, res);
    }
    Tcl_DecrRefCount(pushed);
    if (hold != NULL) {
	Tcl_DecrRefCount(hold);
    }
    return rc;

  bad:
    if (sectNotes != NULL) {
	Tcl_DecrRefCount(sectNotes);
    }
    ERR(interp, "PARSE", "type parse: \"%s\" is not {TYPE}content, "
	    "{{TYPE}(notes)}content or {(notes)}content", text);
    return TCL_ERROR;
}

void
TclTypedSigRetain(void *sigv)
{
    if (sigv != NULL) {
	((TclTypedSig *) sigv)->refCount++;
    }
}

void
TclTypeDecrIf(Tcl_Obj *o)
{
    if (o != NULL) {
	Tcl_DecrRefCount(o);
    }
}

void
TclTypedSigRelease(void *sigv)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size i;

    if (sig == NULL || --sig->refCount > 0) {
	return;
    }
    for (i = 0; i < sig->n; i++) {
	TypedArg *a = &sig->a[i];

	TclTypeDecrIf(a->name);
	TclTypeDecrIf(a->local);
	TclTypeDecrIf(a->typeText);
	TclTypeDecrIf(a->defval);
	TclTypeDecrIf(a->defcmd);
	TclTypeDecrIf(a->varElem);
	TclTypeDecrIf(a->cache[0]);
	TclTypeDecrIf(a->cache[1]);
	TclTypeDecrIf(a->lname);
    }
    for (i = 0; i < sig->nopts; i++) {
	TclTypeDecrIf(sig->opts[i].opt);
    }
    if (sig->opts != NULL) {
	Tcl_Free(sig->opts);
    }
    if (sig->locals != NULL) {
	Tcl_Free(sig->locals);
    }
    if (sig->pos != NULL) {
	Tcl_Free(sig->pos);
    }
    if (sig->a != NULL) {
	Tcl_Free(sig->a);
    }
    TclTypeDecrIf(sig->optList);
    TclTypeDecrIf(sig->argsText);
    TclTypeDecrIf(sig->retText);
    TclTypeDecrIf(sig->usage);
    TclTypeSLFreeAny(sig->slp);
    Tcl_Free(sig);
}

/* Le type de retour : un type, ou une somme (les étiquettes {/v}). */
static int
RetTypeCheck(Tcl_Interp *interp, Tcl_Obj *text)
{
    Tcl_Size l;
    const char *t = Tcl_GetStringFromObj(text, &l);
    TclType *tp = TclTypeParse(interp, t, l);

    if (tp == NULL) {
	const char *dot = strrchr(t, '/');
	TclType *sum = (dot != NULL && dot > t)
		? TclTypeParse(interp, t, dot - t) : NULL;

	if (sum != NULL && sum->kind == TCLT_SUM
		&& TclTypeFieldIndex(sum, dot + 1) >= 0) {
	    Tcl_ResetResult(interp);
	    return TCL_OK;		/* {S/v}f : toujours la variante v */
	}
	(void) TclTypeParse(interp, t, l);	/* le message */
	return TCL_ERROR;
    }
    return TCL_OK;
}

/* Une liste invalide qui a un {T}nom (une accolade fermante collée à un
 * nom) : une signature typée ; sinon l'erreur classique de la liste. */
static int
LooksTyped(const char *t, Tcl_Size len)
{
    Tcl_Size i;

    for (i = 0; i + 1 < len; i++) {
	if (t[i] == '}' && !TclIsSpaceProc(t[i + 1]) && t[i + 1] != '}'
		&& t[i + 1] != '{' && t[i + 1] != ';') {
	    return 1;
	}
    }
    return 0;
}

/* v16q : le type de kind sous un nominal, ou NULL. */
static const TclType *
UnderKind(const TclType *tp, TclTypeKind kind)
{
    while (tp != NULL && tp->kind != kind && tp->under != NULL) {
	tp = tp->under;
    }
    return (tp != NULL && tp->kind == kind) ? tp : NULL;
}

static int
IsFlagType(const TclType *tp)
{
    return tp != NULL && tp->reserved && strcmp(tp->name, "flag") == 0;
}

/* Le nom d'une variante : son nom, ou le texte d'une variante littérale. */
static Tcl_Obj *
VariantName(const TclTypeField *f)
{
    return f->name != NULL ? f->name : f->literal;
}

/* Le nom sans son « - » éventuel. */
static Tcl_Obj *
OptLocalName(Tcl_Obj *name)
{
    Tcl_Size l;
    const char *t = Tcl_GetStringFromObj(name, &l);

    if (l > 1 && t[0] == '-') {
	return Tcl_NewStringObj(t + 1, l - 1);
    }
    if (l > 3 && memcmp(t + l - 3, "...", 3) == 0) {
	return Tcl_NewStringObj(t, l - 3);	/* v16y : args... */
    }
    return name;
}

static int
AddOpt(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size *capPtr,
	Tcl_Obj *name, Tcl_Size arg, Tcl_Size variant, Tcl_Size gfield,
	Tcl_Size dep, int nvals, int byName, int isFlag)
{
    Tcl_Size l, i;
    const char *t = Tcl_GetStringFromObj(name, &l);
    OptEntry *e;
    Tcl_Obj *opt;

    opt = (l > 0 && t[0] == '-') ? name
	    : Tcl_ObjPrintf("-%s", t);	/* les variantes : sans « - » */
    Tcl_IncrRefCount(opt);
    for (i = 0; i < sig->nopts; i++) {
	if (strcmp(Tcl_GetString(sig->opts[i].opt), Tcl_GetString(opt)) == 0) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("option \"%s\" is defined "
		    "twice", Tcl_GetString(opt)));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "PROCARGS", (char *) NULL);
	    Tcl_DecrRefCount(opt);
	    return TCL_ERROR;
	}
    }
    if (sig->nopts == *capPtr) {
	*capPtr = (*capPtr == 0) ? 8 : 2 * *capPtr;
	sig->opts = (OptEntry *) Tcl_Realloc(sig->opts,
		sizeof(OptEntry) * *capPtr);
    }
    e = &sig->opts[sig->nopts++];
    e->opt = opt;
    e->arg = arg;
    e->variant = variant;
    e->gfield = gfield;
    e->dep = dep;
    e->nvals = nvals;
    e->byName = byName;
    e->isFlag = isFlag;
    return TCL_OK;
}

/* Les options d'une somme (options exclusives) : une par variante ; une
 * variante produit prend ses champs sans « - » à la suite, ses champs
 * « -x » sont des options dépendantes. gfield >= 0 : dans un groupe. */
static int
AddSumOpts(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size *capPtr,
	const TclType *sum, Tcl_Size arg, Tcl_Size gfield)
{
    Tcl_Size v, d;

    for (v = 0; v < sum->nfields; v++) {
	const TclTypeField *f = &sum->fields[v];
	const TclType *vp;
	Tcl_Obj *vn = VariantName(f);

	if (vn == NULL) {
	    continue;
	}
	if (f->type == NULL || IsFlagType(f->type)) {
	    if (AddOpt(interp, sig, capPtr, vn, arg, v, gfield, -1, 0, 0, 1)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	} else if (gfield < 0 && (vp = UnderKind(f->type, TCLT_PRODUCT))
		!= NULL) {
	    int nv = 0;

	    for (d = 0; d < vp->nfields; d++) {
		if (vp->fields[d].name != NULL
			&& Tcl_GetString(vp->fields[d].name)[0] != '-') {
		    nv++;
		}
	    }
	    if (AddOpt(interp, sig, capPtr, vn, arg, v, -1, -1, nv, 0, 0)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    for (d = 0; d < vp->nfields; d++) {
		const TclTypeField *df = &vp->fields[d];

		if (df->name != NULL && Tcl_GetString(df->name)[0] == '-') {
		    int fl = IsFlagType(df->type);

		    if (AddOpt(interp, sig, capPtr, df->name, arg, v, -1, d,
			    fl ? 0 : 1, 0, fl) != TCL_OK) {
			return TCL_ERROR;
		    }
		}
	    }
	} else if (AddOpt(interp, sig, capPtr, vn, arg, v, gfield, -1, 1, 0, 0)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
    }
    return TCL_OK;
}

static Tcl_Size
SumVariantByName(const TclType *sum, const char *name)
{
    Tcl_Size v;

    for (v = 0; v < sum->nfields; v++) {
	Tcl_Obj *vn = VariantName(&sum->fields[v]);

	if (vn != NULL && strcmp(Tcl_GetString(vn), name) == 0) {
	    return v;
	}
    }
    return -1;
}

static void
AppendSumUsage(Tcl_Obj *u, const TclType *sum)
{
    Tcl_Size v, d;

    Tcl_AppendToObj(u, "?", 1);
    for (v = 0; v < sum->nfields; v++) {
	const TclTypeField *f = &sum->fields[v];
	const TclType *vp;
	Tcl_Obj *vn = VariantName(f);

	if (vn == NULL) {
	    continue;
	}
	Tcl_AppendStringsToObj(u, v > 0 ? "|-" : "-", Tcl_GetString(vn),
		(char *) NULL);
	if (f->type == NULL || IsFlagType(f->type)) {
	    continue;
	}
	if ((vp = UnderKind(f->type, TCLT_PRODUCT)) != NULL) {
	    for (d = 0; d < vp->nfields; d++) {
		const char *dn = vp->fields[d].name
			? Tcl_GetString(vp->fields[d].name) : "?";

		if (dn[0] != '-') {
		    Tcl_AppendStringsToObj(u, " ", dn, (char *) NULL);
		}
	    }
	    for (d = 0; d < vp->nfields; d++) {
		const char *dn = vp->fields[d].name
			? Tcl_GetString(vp->fields[d].name) : "?";

		if (dn[0] == '-') {
		    Tcl_AppendStringsToObj(u, " ?", dn,
			    IsFlagType(vp->fields[d].type) ? "?" : " value?",
			    (char *) NULL);
		}
	    }
	} else {
	    Tcl_AppendToObj(u, " value", -1);
	}
    }
    Tcl_AppendToObj(u, "?", 1);
}

static int
CompareObjStr(const void *a, const void *b)
{
    return strcmp(Tcl_GetString(*(Tcl_Obj *const *) a),
	    Tcl_GetString(*(Tcl_Obj *const *) b));
}

/*
 * v16r : {*}T, {**}T en tête d'une annotation de livraison (type de retour
 * d'une procédure, type {…}mot) : la valeur est vérifiée comme un T, puis
 * rendue DÉPLIÉE, en données Tcl ordinaires : {*} une liste (les valeurs,
 * comme $P(*)), {**} un dict (les noms et les valeurs), en profondeur. Rend
 * 0, 1 ou 2 ; *textPtr perd le préfixe (nouvel objet, référence gardée).
 */
static int
UnfoldPrefix(Tcl_Obj **textPtr)
{
    Tcl_Size l;
    const char *t = Tcl_GetStringFromObj(*textPtr, &l);
    int mode = 0, skip = 0;

    if (l >= 4 && strncmp(t, "{**}", 4) == 0) {
	mode = 2;
	skip = 4;
    } else if (l >= 3 && strncmp(t, "{*}", 3) == 0) {
	mode = 1;
	skip = 3;
    }
    if (mode != 0) {
	Tcl_Obj *rest = Tcl_NewStringObj(t + skip, l - skip);

	Tcl_IncrRefCount(rest);
	Tcl_DecrRefCount(*textPtr);
	*textPtr = rest;
    }
    return mode;
}

/* {**} : la valeur en dicts (produits : nom -> valeur ; somme : nom de la
 * variante -> valeur ; listes et dicts : leurs éléments), en profondeur.
 * Objet neuf ou partagé, sans référence propre. */
static Tcl_Obj *
DictUnfold(Tcl_Obj *obj, const TclType *tp)
{
    Tcl_Obj *content = NULL, **elv, *res;
    TclType *own = NULL;
    int variant = -1;
    Tcl_Size n, i;

    if (TclAnnotInfo(obj, &content, &own, &variant, NULL) == 1
	    && content != NULL && own != NULL) {
	tp = own;
	obj = content;
    } else {
	variant = -1;
	obj = TCL_ANNOT_CONTENT(obj);
    }
    while (tp != NULL && tp->under != NULL && tp->kind != TCLT_PRODUCT
	    && tp->kind != TCLT_LIST && tp->kind != TCLT_DICT
	    && tp->kind != TCLT_SUM) {
	tp = tp->under;
    }
    if (tp == NULL || (tp->kind != TCLT_PRODUCT && tp->kind != TCLT_LIST
	    && tp->kind != TCLT_DICT && tp->kind != TCLT_SUM)) {
	return TclTypeDeepContent(obj);
    }
    if (TclIsCompact(obj)) {
	/* en cases : la liste des éléments gardée à côté des cases */
	Tcl_Obj *c = TclCompactCache(obj);

	if (c == NULL) {
	    return TclTypeDeepContent(obj);
	}
	obj = c;
    }
    switch (tp->kind) {
    case TCLT_PRODUCT:
	res = Tcl_NewDictObj();
	if (Tcl_ListObjGetElements(NULL, obj, &n, &elv) == TCL_OK) {
	    for (i = 0; i < n && i < tp->nfields; i++) {
		const TclTypeField *f = &tp->fields[i];

		Tcl_DictObjPut(NULL, res, f->name != NULL ? f->name
			: Tcl_NewWideIntObj(i), DictUnfold(elv[i], f->type));
	    }
	}
	break;
    case TCLT_LIST:
	res = Tcl_NewListObj(0, NULL);
	if (Tcl_ListObjGetElements(NULL, obj, &n, &elv) == TCL_OK) {
	    for (i = 0; i < n; i++) {
		Tcl_ListObjAppendElement(NULL, res, DictUnfold(elv[i],
			tp->elem));
	    }
	}
	break;
    case TCLT_DICT: {
	Tcl_DictSearch search;
	Tcl_Obj *k, *v;
	int done;

	res = Tcl_NewDictObj();
	if (Tcl_DictObjFirst(NULL, obj, &search, &k, &v, &done) == TCL_OK) {
	    for (; !done; Tcl_DictObjNext(&search, &k, &v, &done)) {
		Tcl_DictObjPut(NULL, res, TclTypeDeepContent(k),
			DictUnfold(v, tp->elem));
	    }
	    Tcl_DictObjDone(&search);
	}
	break;
    }
    default: {				/* TCLT_SUM */
	const TclTypeField *f;

	if (TclSumTagged(tp)) {		/* v16w : "v charge" */
	    Tcl_Obj *pl = NULL;

	    variant = TclSumDecode(tp, obj, &pl);
	    if (pl != NULL) {
		obj = pl;
	    }
	}
	if (variant < 0) {
	    variant = TclTypeSumCurrent(tp, obj);
	}
	if (variant < 0 || variant >= tp->nfields) {
	    res = TclTypeDeepContent(obj);
	    break;
	}
	f = &tp->fields[variant];
	if (f->type == NULL) {
	    res = obj;			/* une variante littérale : elle-même */
	} else if (f->name != NULL) {
	    res = Tcl_NewDictObj();
	    Tcl_DictObjPut(NULL, res, f->name, DictUnfold(obj, f->type));
	} else {
	    res = DictUnfold(obj, f->type);
	}
	break;
    }
    }
    return res;
}

static Tcl_Obj *
Unfold(Tcl_Obj *value, int mode)
{
    return (mode == 2) ? DictUnfold(value, NULL) : TclTypeDeepContent(value);
}

/* type {{*}T}mot, type {{**}T}mot : le cast explicite, puis le dépliage,
 * rangé dans le résultat de l'interpréteur. TCL_CONTINUE : pas de préfixe
 * (le cas ordinaire). */
int
TclTypeCastWordUnfold(Tcl_Interp *interp, Tcl_Obj *word)
{
    Tcl_Obj *top = NULL, *popped, *text, *pushed, *res = NULL;
    int mode, rc;

    if (!TclIsAnnotated(word)) {
	return TCL_CONTINUE;
    }
    popped = TclAnnotPopTop(word, &top);
    if (popped == NULL || top == NULL) {
	if (popped != NULL) {
	    TclDiscard(popped);
	}
	return TCL_CONTINUE;
    }
    text = Tcl_DuplicateObj(top);
    Tcl_IncrRefCount(text);
    mode = UnfoldPrefix(&text);
    if (mode == 0) {
	Tcl_DecrRefCount(text);
	TclDiscard(popped);
	return TCL_CONTINUE;
    }
    Tcl_IncrRefCount(popped);
    pushed = TclAnnotPush(popped, text);
    Tcl_IncrRefCount(pushed);
    rc = TclAnnotCastWord(interp, pushed, &res);
    if (rc == TCL_OK) {
	Tcl_IncrRefCount(res);
	Tcl_SetObjResult(interp, Unfold(res, mode));
	Tcl_DecrRefCount(res);
    } else if (rc == TCL_CONTINUE) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("type {%s}: nothing to cast",
		Tcl_GetString(top)));
	rc = TCL_ERROR;
    }
    Tcl_DecrRefCount(pushed);
    Tcl_DecrRefCount(popped);
    Tcl_DecrRefCount(text);
    return rc;
}

/*
 * À la définition (proc NOM ARGS CORPS) : *sigPtr reçoit la signature, ou
 * NULL pour une procédure classique (ni liste typée, ni type de retour).
 * *typedArgsPtr : la liste d'arguments est un produit (la procédure est
 * alors créée avec la liste « args », la signature lie les champs).
 */
static int TypedProcSig(Tcl_Interp *interp, Tcl_Obj *nameObj,
	Tcl_Obj *argsObj, void **sigPtr, int *typedArgsPtr);

/*
 * v16u : les types d'une signature se lisent dans l'espace de noms de la
 * procédure (proc {point}::geom::mk {...} : ::geom::point), comme son corps.
 */
int
TclTypedProcSig(Tcl_Interp *interp, Tcl_Obj *nameObj, Tcl_Obj *argsObj,
	void **sigPtr, int *typedArgsPtr)
{
    return TclTypedProcSigNs(interp, NULL, nameObj, argsObj, sigPtr,
	    typedArgsPtr);
}

/* v17k : l'espace des types donné par l'appelant (une méthode TclOO : celui
 * de sa classe), ou, si NULL, celui du nom (proc, apply). */
int
TclTypedProcSigNs(Tcl_Interp *interp, Tcl_Namespace *typeNsPtr,
	Tcl_Obj *nameObj, Tcl_Obj *argsObj, void **sigPtr, int *typedArgsPtr)
{
    TypeData *d = TclTypeGetData(interp);
    Namespace *nsPtr = (Namespace *) typeNsPtr, *altNsPtr, *cxtNsPtr, *save;
    const char *simple;
    int rc;

    if (d == NULL) {
	return TypedProcSig(interp, nameObj, argsObj, sigPtr, typedArgsPtr);
    }
    if (nsPtr == NULL) {
	TclGetNamespaceForQualName(interp, TclGetString(nameObj), NULL, 0,
		&nsPtr, &altNsPtr, &cxtNsPtr, &simple);
    }
    save = d->ctxNs;
    if (nsPtr != NULL) {
	d->ctxNs = nsPtr;
    }
    rc = TypedProcSig(interp, nameObj, argsObj, sigPtr, typedArgsPtr);
    d->ctxNs = save;
    return rc;
}

/* Le type de retour porté par l'annotation d'un nom (proc {T}nom) ou d'une
 * lambda (apply {T}{args corps}) : *retPtr (compté) ou NULL. */
static int
RetFromName(Tcl_Interp *interp, Tcl_Obj *nameObj, Tcl_Obj **retPtr,
	int *unfoldPtr)
{
    Tcl_Obj *ret, *top = NULL, *popped;
    TclType *tp = NULL;

    *retPtr = NULL;
    *unfoldPtr = 0;
    if (!TclIsAnnotated(nameObj)) {
	return TCL_OK;
    }
    popped = TclAnnotPopTop(nameObj, &top);
    if (popped != NULL) {
	ret = Tcl_DuplicateObj(top);
	TclDiscard(popped);
    } else if (TclAnnotInfo(nameObj, NULL, &tp, NULL, NULL) == 1
	    && tp != NULL) {
	ret = Tcl_NewStringObj(tp->name, -1);	/* déjà résolue */
    } else {
	return TCL_OK;
    }
    Tcl_IncrRefCount(ret);
    *unfoldPtr = UnfoldPrefix(&ret);
    if (Tcl_GetCharLength(ret) == 0 || Tcl_GetString(ret)[0] == '@') {
	Tcl_DecrRefCount(ret);		/* proc {}f, une note @ : rien */
	*unfoldPtr = 0;
	return TCL_OK;
    }
    if (RetTypeCheck(interp, ret) != TCL_OK) {
	Tcl_Obj *msg = Tcl_ObjPrintf("bad return type {%s}: ",
		Tcl_GetString(ret));

	Tcl_AppendObjToObj(msg, Tcl_GetObjResult(interp));
	Tcl_SetObjResult(interp, msg);
	Tcl_DecrRefCount(ret);
	return TCL_ERROR;
    }
    *retPtr = ret;
    return TCL_OK;
}

/*
 * v16z : apply {T}{args corps ?ns?} -- une lambda est une procédure sans nom,
 * son type de retour est l'annotation du mot lambda.
 *
 * TclTypedLambdaFor : l'objet lambda à convertir. Le littéral {T}{...} est
 * refait à chaque exécution (::tcl::annotraw copie le contenu) : sans cache,
 * la Proc serait reconstruite à chaque appel. La table d'interpréteur garde
 * une lambda par texte "{T}contenu" ; au-delà de LAMBDAS_MAX entrées, elle
 * est vidée. Une valeur qui porte aussi des notes n'est pas mise en cache.
 * Rend un objet non possédé.
 *
 * TclTypedLambdaRet : pose le type de retour sur la signature d'une Proc
 * neuve (créée au besoin).
 */
#define LAMBDAS_MAX 512

Tcl_Obj *
TclTypedLambdaFor(Tcl_Interp *interp, Tcl_Obj *lambdaObj)
{
    TypeData *d = TclTypeGetData(interp);
    Tcl_Obj *content = TCL_ANNOT_CONTENT(lambdaObj), *raw;
    Tcl_HashEntry *hPtr;
    Tcl_DString key;
    Tcl_Size len;
    const char *t;
    int isNew;

    raw = TclAnnotRawText(lambdaObj);
    if (d == NULL || raw == NULL) {
	return content;
    }
    Tcl_DStringInit(&key);
    Tcl_DStringAppend(&key, "{", 1);
    t = Tcl_GetStringFromObj(raw, &len);
    Tcl_DStringAppend(&key, t, len);
    Tcl_DStringAppend(&key, "}", 1);
    t = Tcl_GetStringFromObj(content, &len);
    Tcl_DStringAppend(&key, t, len);
    hPtr = Tcl_FindHashEntry(&d->lambdas, Tcl_DStringValue(&key));
    if (hPtr == NULL) {
	if (d->lambdas.numEntries >= LAMBDAS_MAX) {
	    TclTypeLambdasFlush(d);
	}
	hPtr = Tcl_CreateHashEntry(&d->lambdas, Tcl_DStringValue(&key),
		&isNew);
	Tcl_IncrRefCount(content);
	Tcl_SetHashValue(hPtr, content);
    }
    Tcl_DStringFree(&key);
    return (Tcl_Obj *) Tcl_GetHashValue(hPtr);
}

int
TclTypedLambdaRet(Tcl_Interp *interp, Tcl_Obj *lambdaObj,
	Tcl_Namespace *nsPtr, void **sigPtr)
{
    TclTypedSig *sig = (TclTypedSig *) *sigPtr;
    TypeData *d = TclTypeGetData(interp);
    Namespace *save = NULL;
    Tcl_Obj *ret = NULL;
    int unfold = 0, rc;

    if (d != NULL) {
	save = d->ctxNs;	/* les types de l'espace de noms de la lambda */
	d->ctxNs = (Namespace *) nsPtr;
    }
    rc = RetFromName(interp, lambdaObj, &ret, &unfold);
    if (d != NULL) {
	d->ctxNs = save;
    }
    if (rc != TCL_OK) {
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "PROCARGS", (char *) NULL);
	return TCL_ERROR;
    }
    if (ret == NULL) {
	return TCL_OK;
    }
    if (sig == NULL) {
	sig = (TclTypedSig *) Tcl_Alloc(sizeof(TclTypedSig));
	memset(sig, 0, sizeof(TclTypedSig));
	sig->refCount = 1;
	sig->n = -1;
	sig->vpos = -1;
	*sigPtr = sig;
    }
    TclTypeDecrIf(sig->retText);
    sig->retText = ret;
    sig->unfold = unfold;
    sig->retTp = NULL;
    return TCL_OK;
}

static int
TypedProcSig(Tcl_Interp *interp, Tcl_Obj *nameObj, Tcl_Obj *argsObj,
	void **sigPtr, int *typedArgsPtr)
{
    Tcl_Obj *ret = NULL, *uopt = NULL, *upos = NULL;
    Tcl_Size len, n, i, cap = 0;
    int unfold = 0;
    const char *text = Tcl_GetStringFromObj(argsObj, &len);
    TclType *prod = NULL;
    TclTypedSig *sig;

    *sigPtr = NULL;
    *typedArgsPtr = 0;
    if (RetFromName(interp, nameObj, &ret, &unfold) != TCL_OK) {
	return TCL_ERROR;
    }
    if (Tcl_ListObjLength(NULL, argsObj, &n) == TCL_OK) {
	/* une liste valide reste classique ({a b}, {a {b 2}}) ; avec des
	 * « ; », elle est typée si elle se lit comme un produit */
	if (memchr(text, ';', len) != NULL) {
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    prod = TclTypeParse(interp, text, len);
	    if (prod == NULL || prod->kind != TCLT_PRODUCT) {
		prod = NULL;
	    }
	    Tcl_RestoreInterpState(interp, st);
	}
    } else if (LooksTyped(text, len)) {
	prod = TclTypeParse(interp, text, len);
	if (prod == NULL || prod->kind != TCLT_PRODUCT) {
	    if (prod != NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("a typed argument list "
			"is a product: {{T}a; {T}b ?= v}, not %s", prod->name));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "PROCARGS",
			(char *) NULL);
	    }
	    if (ret != NULL) {
		Tcl_DecrRefCount(ret);
	    }
	    return TCL_ERROR;
	}
    }
    if (prod == NULL && ret == NULL) {
	return TCL_OK;			/* procédure classique */
    }
    sig = (TclTypedSig *) Tcl_Alloc(sizeof(TclTypedSig));
    memset(sig, 0, sizeof(TclTypedSig));
    sig->refCount = 1;
    sig->n = -1;
    sig->vpos = -1;
    sig->retText = ret;
    sig->unfold = (ret != NULL) ? unfold : 0;
    if (prod != NULL) {
	uopt = Tcl_NewObj();
	upos = Tcl_NewObj();
	Tcl_IncrRefCount(uopt);
	Tcl_IncrRefCount(upos);
	sig->n = prod->nfields;
	sig->a = (TypedArg *) Tcl_Alloc(sizeof(TypedArg) * (prod->nfields + 1));
	memset(sig->a, 0, sizeof(TypedArg) * (prod->nfields + 1));
	sig->pos = (Tcl_Size *) Tcl_Alloc(sizeof(Tcl_Size)
		* (prod->nfields + 1));
	for (i = 0; i < prod->nfields; i++) {
	    TclTypeField *f = &prod->fields[i];
	    TypedArg *a = &sig->a[i];
	    const char *nm;
	    const TclType *st;
	    Tcl_Obj *u;

	    if (f->name == NULL || f->type == NULL) {
		Tcl_SetObjResult(interp, Tcl_NewStringObj("every field of a "
			"typed argument list needs a type and a name", -1));
		goto sigError;
	    }
	    nm = Tcl_GetString(f->name);
	    a->name = f->name;
	    Tcl_IncrRefCount(a->name);
	    a->local = OptLocalName(f->name);
	    Tcl_IncrRefCount(a->local);
	    a->typeText = TypeTextObj(f->type, 2);
	    if (f->defval) {
		a->defval = f->defval;
		Tcl_IncrRefCount(a->defval);
	    }
	    if (f->defcmd) {
		a->defcmd = f->defcmd;
		Tcl_IncrRefCount(a->defcmd);
	    }
	    a->tp = f->type;
	    a->lidx = -1;
	    if (f->type->kind == TCLT_VAR) {
		/* {var.T}n, {var.T}-o : un lien vers la variable de l'appelant
		 * (v16y : aussi pour une option) */
		a->isVar = 1;
		if (f->type->elem != NULL
			&& !TclTypeIsPlainString(f->type->elem)) {
		    a->varElem = TypeTextObj(f->type->elem, 2);
		}
	    }
	    if (nm[0] == '-') {
		/* v16q : une option */
		if (Tcl_GetCharLength(uopt) > 0) {
		    Tcl_AppendToObj(uopt, " ", 1);
		}
		if (IsFlagType(f->type)) {
		    a->optKind = OPT_SCALAR;
		    a->isFlag = 1;
		    if (AddOpt(interp, sig, &cap, f->name, i, -1, -1, -1, 0, 0,
			    1) != TCL_OK) {
			goto sigError;
		    }
		    Tcl_AppendStringsToObj(uopt, "?", nm, "?", (char *) NULL);
		} else if ((st = UnderKind(f->type, TCLT_SUM)) != NULL) {
		    a->optKind = OPT_EXCL;
		    a->sub = (TclType *) st;
		    if (AddOpt(interp, sig, &cap, f->name, i, -1, -1, -1, 1, 1,
			    0) != TCL_OK
			    || AddSumOpts(interp, sig, &cap, st, i, -1)
			    != TCL_OK) {
			goto sigError;
		    }
		    if (a->defcmd != NULL || (a->defval != NULL
			    && SumVariantByName(st, Tcl_GetString(a->defval))
			    < 0)) {
			Tcl_SetObjResult(interp, Tcl_ObjPrintf("the default of "
				"option \"%s\" must name one of its variants",
				nm));
			goto sigError;
		    }
		    AppendSumUsage(uopt, st);
		} else if ((st = UnderKind(f->type, TCLT_PRODUCT)) != NULL) {
		    Tcl_Size g;

		    a->optKind = OPT_GROUP;
		    a->sub = (TclType *) st;
		    for (g = 0; g < st->nfields; g++) {
			const TclTypeField *gf = &st->fields[g];
			const TclType *gs;

			if (gf->name == NULL || gf->type == NULL) {
			    continue;
			}
			if (g > 0) {
			    Tcl_AppendToObj(uopt, " ", 1);
			}
			if (IsFlagType(gf->type)) {
			    if (AddOpt(interp, sig, &cap, gf->name, i, -1, g, -1,
				    0, 0, 1) != TCL_OK) {
				goto sigError;
			    }
			    Tcl_AppendStringsToObj(uopt, "?-",
				    Tcl_GetString(gf->name), "?", (char *) NULL);
			} else if ((gs = UnderKind(gf->type, TCLT_SUM)) != NULL) {
			    if (AddOpt(interp, sig, &cap, gf->name, i, -1, g, -1,
				    1, 1, 0) != TCL_OK
				    || AddSumOpts(interp, sig, &cap, gs, i, g)
				    != TCL_OK) {
				goto sigError;
			    }
			    AppendSumUsage(uopt, gs);
			} else {
			    if (AddOpt(interp, sig, &cap, gf->name, i, -1, g, -1,
				    1, 0, 0) != TCL_OK) {
				goto sigError;
			    }
			    Tcl_AppendStringsToObj(uopt, "?-",
				    Tcl_GetString(gf->name), " value?",
				    (char *) NULL);
			}
		    }
		} else {
		    a->optKind = OPT_SCALAR;
		    if (AddOpt(interp, sig, &cap, f->name, i, -1, -1, -1, 1, 0,
			    0) != TCL_OK) {
			goto sigError;
		    }
		    Tcl_AppendStringsToObj(uopt, "?", nm,
			    a->isVar ? " varName?" : " value?", (char *) NULL);
		}
		continue;
	    }
	    if (!a->defval && !a->defcmd) {
		const TclType *pt = UnderKind(f->type, TCLT_PRODUCT);
		Tcl_Size j;

		if (pt != NULL && pt->nfields > 0) {
		    a->allDefault = 1;
		    for (j = 0; j < pt->nfields; j++) {
			if (!pt->fields[j].defval && !pt->fields[j].defcmd) {
			    a->allDefault = 0;
			}
		    }
		}
	    }
	    u = upos;
	    if (Tcl_GetCharLength(u) > 0) {
		Tcl_AppendToObj(u, " ", 1);
	    }
	    if (strlen(nm) > 3 && strcmp(nm + strlen(nm) - 3, "...") == 0) {
		/* v16y : {T}nom... : variadique, n'importe où ; sans défaut,
		 * au moins une fois ; un produit s'étale sur ses champs */
		const TclType *pt = UnderKind(f->type, TCLT_PRODUCT);
		Tcl_Obj *words, *et;
		const char *ett;
		Tcl_Size k;

		if (sig->vpos >= 0) {
		    Tcl_SetObjResult(interp, Tcl_NewStringObj("a typed "
			    "argument list has at most one variadic field", -1));
		    goto sigError;
		}
		if (a->isVar) {
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf("variadic field "
			    "\"%s\" cannot be a var.T", nm));
		    goto sigError;
		}
		a->group = (pt != NULL && pt->nfields > 0) ? pt->nfields : 1;
		a->vmin = !(a->defval || a->defcmd);
		a->allDefault = 0;
		/* la locale est une liste de T */
		et = a->typeText;
		ett = Tcl_GetString(et);
		a->typeText = (strpbrk(ett, " ;,|") != NULL)
			? Tcl_ObjPrintf("list.{%s}", ett)
			: Tcl_ObjPrintf("list.%s", ett);
		Tcl_IncrRefCount(a->typeText);
		Tcl_DecrRefCount(et);
		words = Tcl_NewObj();
		for (k = 0; k < a->group; k++) {
		    Tcl_AppendStringsToObj(words, k ? " " : "",
			    Tcl_GetString(pt != NULL && pt->nfields > 0
				? pt->fields[k].name : a->local), (char *) NULL);
		}
		Tcl_IncrRefCount(words);
		if (a->vmin) {
		    Tcl_AppendPrintfToObj(u, "%s ?%s ...?", Tcl_GetString(words),
			    Tcl_GetString(words));
		} else {
		    Tcl_AppendPrintfToObj(u, "?%s ...?", Tcl_GetString(words));
		}
		Tcl_DecrRefCount(words);
		sig->vpos = sig->npos;
		sig->pos[sig->npos++] = i;
		continue;
	    }
	    if (sig->vpos >= 0 && (a->defval || a->defcmd || a->allDefault)) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("argument \"%s\" after "
			"a variadic field cannot have a default", nm));
		goto sigError;
	    }
	    if (i == prod->nfields - 1 && strcmp(nm, "args") == 0
		    && sig->vpos < 0
		    && f->type->kind == TCLT_LIST && f->type->arity < 0
		    && !a->defval && !a->defcmd) {
		sig->rest = 1;
		Tcl_AppendToObj(u, "?arg ...?", -1);
		continue;
	    }
	    if (i == prod->nfields - 1 && strcmp(nm, "args") == 0
		    && sig->vpos < 0 && f->type->kind == TCLT_DICT
		    && !a->defval && !a->defcmd) {
		/* 17 déc. : {dict.T}args, des paires clé valeur */
		sig->rest = 1;
		sig->restDict = 1;
		Tcl_AppendToObj(u, "?key value ...?", -1);
		continue;
	    }
	    sig->pos[sig->npos++] = i;
	    if (a->defval || a->defcmd || a->allDefault) {
		Tcl_AppendStringsToObj(u, "?", nm, "?", (char *) NULL);
	    } else {
		Tcl_AppendToObj(u, nm, -1);
	    }
	}
	if (Tcl_GetCharLength(uopt) > 0) {
	    Tcl_AppendToObj(uopt, " ?--?", -1);	/* la fin des options */
	}
	if (Tcl_GetCharLength(uopt) > 0 && Tcl_GetCharLength(upos) > 0) {
	    Tcl_AppendToObj(uopt, " ", 1);
	}
	Tcl_AppendObjToObj(uopt, upos);
	sig->usage = uopt;
	Tcl_DecrRefCount(upos);
	if (sig->nopts > 0) {
	    Tcl_Obj **names = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *)
		    * sig->nopts);

	    for (i = 0; i < sig->nopts; i++) {
		names[i] = sig->opts[i].opt;
	    }
	    qsort(names, sig->nopts, sizeof(Tcl_Obj *), CompareObjStr);
	    sig->optList = Tcl_NewObj();
	    Tcl_IncrRefCount(sig->optList);
	    for (i = 0; i < sig->nopts; i++) {
		Tcl_AppendStringsToObj(sig->optList, i == 0 ? "" : ", ",
			Tcl_GetString(names[i]), (char *) NULL);
	    }
	    /* -- termine les options : rappelé comme dans regexp */
	    Tcl_AppendToObj(sig->optList, " or --", -1);
	    Tcl_Free(names);
	}
	sig->argsText = TypeTextObj(prod, 1);
	*typedArgsPtr = 1;
    }
    *sigPtr = sig;
    return TCL_OK;

  sigError:
    Tcl_SetErrorCode(interp, "TCL", "TYPE", "PROCARGS", (char *) NULL);
    TclTypeDecrIf(uopt);
    TclTypeDecrIf(upos);
    TclTypedSigRelease(sig);
    return TCL_ERROR;
}

static int
TypedArgsWrong(Tcl_Interp *interp, TclTypedSig *sig, CallFrame *framePtr,
	Tcl_Size skip)
{
    Tcl_Obj *msg = Tcl_NewStringObj("wrong # args: should be \"", -1);
    Tcl_Size i;

    for (i = 0; i < skip; i++) {
	Tcl_AppendObjToObj(msg, framePtr->objv[i]);
	Tcl_AppendToObj(msg, " ", 1);
    }
    Tcl_AppendObjToObj(msg, sig->usage);
    Tcl_AppendToObj(msg, "\"", 1);
    Tcl_SetObjResult(interp, msg);
    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
    return TCL_ERROR;
}

static int
TypedArgError(Tcl_Interp *interp, TypedArg *a)
{
    Tcl_Obj *msg = Tcl_ObjPrintf("%s \"%s\": ", a->optKind ? "option"
	    : "argument", Tcl_GetString(a->name));

    Tcl_AppendObjToObj(msg, Tcl_GetObjResult(interp));
    Tcl_SetObjResult(interp, msg);
    if (a->tp != NULL && !a->tp->nominal && a->tp->variantOf == NULL
	    && (a->tp->kind == TCLT_PRODUCT || a->tp->kind == TCLT_SUM)) {
	/* un produit écrit dans la signature : son texte, pas prod<…> (v18b :
	 * pas un type de variante, qui a un nom lisible) */
	Tcl_Obj *txt = Tcl_ObjPrintf("{%s}", Tcl_GetString(a->typeText));

	Tcl_IncrRefCount(txt);
	TclTypeResultRename(interp, a->tp->name, Tcl_GetString(txt));
	Tcl_DecrRefCount(txt);
    }
    return TCL_ERROR;
}

/* Le champ (un champ positionnel ou le reste) attend-il une somme (dont une
 * étiquette {/v} nomme la variante) ? -1 : aucun champ. */
static int
LabelForSum(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size field)
{
    TclType *tp;

    if (field < 0) {
	return 0;
    }
    tp = TclAnnotTypeOf(interp, sig->a[field].typeText);
    if (tp != NULL && field == sig->n - 1 && sig->rest) {
	tp = tp->elem;
    }
    return UnderKind(tp, TCLT_SUM) != NULL;
}

/* Déclare la locale nameObj, de type typeText, valeur v. */
static int
DeclareLocalTyped(Tcl_Interp *interp, Tcl_Obj *nameObj, Tcl_Obj *typeText,
	Tcl_Obj *v)
{
    Tcl_Obj *typed = NULL;

    if (TclTypeDeclareTyped(interp, typeText, v, 0, &typed) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(typed);
    if (TclTypedVarDeclare(interp, nameObj, typed) == NULL) {
	Tcl_DecrRefCount(typed);
	return TCL_ERROR;
    }
    Tcl_DecrRefCount(typed);
    return TCL_OK;
}

/* v16s : la locale compilée d'un champ (AddTypedLocals, tclProc.c), par
 * son indice, vérifié par son nom ; NULL si le champ n'en a pas. */
Var *
TclTypeFieldVar(Tcl_Interp *interp, TypedArg *a)
{
    CallFrame *framePtr = ((Interp *) interp)->varFramePtr;
    Tcl_Size i, n = framePtr->numCompiledLocals, ll;
    const char *ln = Tcl_GetStringFromObj(a->local, &ll);

    if (framePtr->localCachePtr == NULL) {
	return NULL;
    }
    if (a->lidx >= 0 && a->lidx < n
	    && localName(framePtr, a->lidx) == a->lname) {
	return &framePtr->compiledLocals[a->lidx];
    }
    for (i = 0; i < n; i++) {
	Tcl_Obj *nm = localName(framePtr, i);
	Tcl_Size l;

	if (nm != NULL && strcmp(Tcl_GetStringFromObj(nm, &l), ln) == 0
		&& l == ll) {
	    a->lidx = i;
	    Tcl_IncrRefCount(nm);	/* tenu : son adresse reste la sienne */
	    TclTypeDecrIf(a->lname);
	    a->lname = nm;
	    return &framePtr->compiledLocals[i];
	}
    }
    return NULL;
}

/* v16s : déclare la locale du champ a (type résolu une fois par génération
 * des types, locale compilée trouvée par son indice). */
static int
DeclareField(Tcl_Interp *interp, TypedArg *a, Tcl_Obj *v)
{
    Tcl_Obj *typed = NULL, *res;
    size_t uid, gen = 0;		/* (initialisé : -Wmaybe-uninitialized sous MinGW) */
    Var *varPtr;

    (void) TclTypesGeneration(interp, &uid, &gen);
    if (a->ctp == NULL || a->ctpGen != gen) {
	a->ctp = TclAnnotTypeOf(interp, a->typeText);
	a->ctpGen = gen;
    }
    if (TclTypeDeclareTypedTp(interp, a->ctp, a->typeText, v, 0, &typed)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    /* 14 décembre : un script, une expression donnés en texte gardent ce
     * texte (le littéral de l'appelant) comme source */
    TclTypedSetSource(typed, v);
    Tcl_IncrRefCount(typed);
    varPtr = TclTypeFieldVar(interp, a);
    res = (varPtr != NULL)
	    ? TclTypedVarDeclareVar(interp, varPtr, NULL, a->local, typed)
	    : TclTypedVarDeclare(interp, a->local, typed);
    Tcl_DecrRefCount(typed);
    return (res != NULL) ? TCL_OK : TCL_ERROR;
}

/* La valeur absente d'une option ou d'un champ : son défaut (ou 0 pour un
 * drapeau), NULL si aucun (la locale reste indéfinie). Référence propre. */
static int
OptDefault(Tcl_Interp *interp, const TclTypeField *f, int isFlag,
	Tcl_Obj **vPtr)
{
    *vPtr = NULL;
    if (f->defval != NULL) {
	*vPtr = f->defval;
    } else if (f->defcmd != NULL) {
	if (Tcl_EvalObjEx(interp, f->defcmd, 0) != TCL_OK) {
	    return TCL_ERROR;
	}
	*vPtr = Tcl_GetObjResult(interp);
    } else if (isFlag) {
	*vPtr = Tcl_NewWideIntObj(0);
    }
    if (*vPtr != NULL) {
	Tcl_IncrRefCount(*vPtr);
    }
    return TCL_OK;
}

/* Cherche un mot d'option : le nom exact, ou un préfixe unique. -1 : aucun
 * (*ambigPtr : plusieurs). */
static Tcl_Size
FindOpt(TclTypedSig *sig, const char *w, Tcl_Size wl, int *ambigPtr)
{
    Tcl_Size i, found = -1, nf = 0;

    *ambigPtr = 0;
    for (i = 0; i < sig->nopts; i++) {
	Tcl_Size ol;
	const char *o = Tcl_GetStringFromObj(sig->opts[i].opt, &ol);

	if (ol == wl && memcmp(o, w, wl) == 0) {
	    return i;
	}
	if (ol > wl && memcmp(o, w, wl) == 0) {
	    found = i;
	    nf++;
	}
    }
    if (nf > 1) {
	*ambigPtr = 1;
	return -1;
    }
    return found;
}

static int
OptErr(Tcl_Interp *interp, const char *code, Tcl_Obj *msg)
{
    Tcl_SetObjResult(interp, msg);
    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", code, (char *) NULL);
    return TCL_ERROR;
}

/*
 * Les options d'un champ : ov[e] est la valeur donnée à l'option e (NULL :
 * absente ; un objet « 1 » pour un drapeau ; le mot, ou la liste des mots
 * pour une variante produit).
 */
/*
 * {var.T}n (argument ou option) : n est liée à la variable de l'appelant
 * nommée par v ; sa valeur courante, si elle existe, doit être un T.
 */
static int
BindVarArg(Tcl_Interp *interp, TypedArg *a, Tcl_Obj *v)
{
    Tcl_Obj *cur, *typed = NULL;

    if (Tcl_UpVar2(interp, "1", Tcl_GetString(TCL_ANNOT_CONTENT(v)),
	    NULL, Tcl_GetString(a->local != NULL ? a->local : a->name), 0)
	    != TCL_OK) {
	return TypedArgError(interp, a);
    }
    if (a->varElem != NULL) {
	cur = Tcl_ObjGetVar2(interp, a->local != NULL ? a->local : a->name,
		NULL, 0);
	if (cur != NULL) {
	    Tcl_IncrRefCount(cur);
	    if (TclTypeDeclareTyped(interp, a->varElem, cur, 0, &typed) != TCL_OK) {
		Tcl_DecrRefCount(cur);
		return TypedArgError(interp, a);
	    }
	    TclDiscard(typed);
	    Tcl_DecrRefCount(cur);
	}
    }
    return TCL_OK;
}

/*
 * v16y : une option absente dont le défaut est calculé ([cmd], $var) est
 * liée après les arguments positionnels : son défaut peut les lire.
 */
static int
OptDeferred(TclTypedSig *sig, Tcl_Size ai, Tcl_Obj **ov)
{
    TypedArg *a = &sig->a[ai];
    Tcl_Size e;

    if (a->optKind != OPT_SCALAR || a->isFlag || a->defcmd == NULL) {
	return 0;
    }
    for (e = 0; e < sig->nopts; e++) {
	if (sig->opts[e].arg == ai && ov[e] != NULL) {
	    return 0;
	}
    }
    return 1;
}

static int
BindOption(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size ai, Tcl_Obj **ov)
{
    TypedArg *a = &sig->a[ai];
    Tcl_Size e, chosen = -1, ce = -1;

    if (a->optKind == OPT_SCALAR) {
	Tcl_Obj *v = NULL;
	TclTypeField fake;
	int slot = 0;
	size_t uid, gen = 0;		/* (initialisé : -Wmaybe-uninitialized sous MinGW) */

	for (e = 0; e < sig->nopts; e++) {
	    if (sig->opts[e].arg == ai && ov[e] != NULL) {
		v = ov[e];
		Tcl_IncrRefCount(v);
	    }
	}
	if (a->isVar) {
	    /* v16y : {var.T}-o NOM : o est la variable NOM de l'appelant */
	    int rc;

	    if (v == NULL) {
		memset(&fake, 0, sizeof(fake));
		fake.defval = a->defval;
		fake.defcmd = a->defcmd;
		if (OptDefault(interp, &fake, 0, &v) != TCL_OK) {
		    return TypedArgError(interp, a);
		}
		if (v == NULL) {
		    return TCL_OK;	/* absente, sans défaut : indéfinie */
		}
	    }
	    rc = BindVarArg(interp, a, v);
	    Tcl_DecrRefCount(v);
	    return rc;
	}
	if ((v == NULL && a->defcmd == NULL) || a->isFlag) {
	    /* le défaut, ou un drapeau : une valeur typée, faite une fois */
	    if (v != NULL) {
		slot = 1;
		Tcl_DecrRefCount(v);
		v = NULL;
	    }
	    (void) TclTypesGeneration(interp, &uid, &gen);
	    if (a->cacheGen != gen) {
		TclTypeDecrIf(a->cache[0]);
		TclTypeDecrIf(a->cache[1]);
		a->cache[0] = a->cache[1] = NULL;
		a->cacheGen = gen;
	    }
	    if (a->cache[slot] == NULL) {
		Tcl_Obj *raw = NULL, *typed = NULL;

		if (slot == 1) {
		    raw = Tcl_NewWideIntObj(1);
		    Tcl_IncrRefCount(raw);
		} else {
		    memset(&fake, 0, sizeof(fake));
		    fake.defval = a->defval;
		    if (OptDefault(interp, &fake, a->isFlag, &raw) != TCL_OK) {
			return TypedArgError(interp, a);
		    }
		    if (raw == NULL) {
			return TCL_OK;	/* absente, sans défaut : indéfinie */
		    }
		}
		if (TclTypeDeclareTyped(interp, a->typeText, raw, 0, &typed)
			!= TCL_OK) {
		    Tcl_DecrRefCount(raw);
		    return TypedArgError(interp, a);
		}
		Tcl_IncrRefCount(typed);
		Tcl_DecrRefCount(raw);
		a->cache[slot] = typed;
	    }
	    {
		Var *fv = TclTypeFieldVar(interp, a);

		if ((fv != NULL ? TclTypedVarDeclareVar(interp, fv, NULL,
			a->local, a->cache[slot])
			: TclTypedVarDeclare(interp, a->local, a->cache[slot]))
			== NULL) {
		    return TypedArgError(interp, a);
		}
	    }
	    return TCL_OK;
	}
	if (v == NULL) {
	    memset(&fake, 0, sizeof(fake));
	    fake.defval = a->defval;
	    fake.defcmd = a->defcmd;
	    if (OptDefault(interp, &fake, a->isFlag, &v) != TCL_OK) {
		return TypedArgError(interp, a);
	    }
	    if (v == NULL) {
		return TCL_OK;		/* absente, sans défaut : indéfinie */
	    }
	}
	if (DeclareField(interp, a, v) != TCL_OK) {
	    Tcl_DecrRefCount(v);
	    return TypedArgError(interp, a);
	}
	Tcl_DecrRefCount(v);
	return TCL_OK;
    }

    if (a->optKind == OPT_EXCL) {
	const TclType *sum = a->sub;
	const TclTypeField *vf;
	const TclType *vp;
	Tcl_Obj *vn;

	for (e = 0; e < sig->nopts; e++) {
	    OptEntry *oe = &sig->opts[e];
	    Tcl_Size v;

	    if (oe->arg != ai || oe->dep >= 0 || ov[e] == NULL) {
		continue;
	    }
	    if (oe->byName) {
		/* -mode ascii : le nom d'une variante sans valeur */
		v = SumVariantByName(sum, Tcl_GetString(ov[e]));
		if (v < 0 || (sum->fields[v].type != NULL
			&& !IsFlagType(sum->fields[v].type))) {
		    Tcl_Obj *msg = Tcl_ObjPrintf("bad value \"%s\" for option "
			    "\"%s\": must be ", Tcl_GetString(ov[e]),
			    Tcl_GetString(a->name));
		    Tcl_Size k, m = 0, tot = 0;

		    for (k = 0; k < sum->nfields; k++) {
			if (sum->fields[k].type == NULL
				|| IsFlagType(sum->fields[k].type)) {
			    tot++;
			}
		    }
		    for (k = 0; k < sum->nfields; k++) {
			if (sum->fields[k].type == NULL
				|| IsFlagType(sum->fields[k].type)) {
			    m++;
			    Tcl_AppendStringsToObj(msg, m == 1 ? "" : m == tot
				    ? " or " : ", ",
				    Tcl_GetString(VariantName(&sum->fields[k])),
				    (char *) NULL);
			}
		    }
		    return OptErr(interp, "VALUE", msg);
		}
	    } else {
		v = oe->variant;
	    }
	    if (chosen >= 0 && chosen != v) {
		return OptErr(interp, "EXCLUSIVE", Tcl_ObjPrintf(
			"options -%s and -%s are exclusive",
			Tcl_GetString(VariantName(&sum->fields[chosen])),
			Tcl_GetString(VariantName(&sum->fields[v]))));
	    }
	    chosen = v;
	    ce = oe->byName ? -1 : e;
	}
	for (e = 0; e < sig->nopts; e++) {
	    OptEntry *oe = &sig->opts[e];

	    if (oe->arg == ai && oe->dep >= 0 && ov[e] != NULL
		    && oe->variant != chosen) {
		return OptErr(interp, "DEPENDENT", Tcl_ObjPrintf(
			"option \"%s\" requires -%s", Tcl_GetString(oe->opt),
			Tcl_GetString(VariantName(&sum->fields[oe->variant]))));
	    }
	}
	if (chosen < 0) {
	    if (a->defval == NULL) {
		return TCL_OK;		/* aucune : indéfinie */
	    }
	    chosen = SumVariantByName(sum, Tcl_GetString(a->defval));
	}
	vf = &sum->fields[chosen];
	vn = VariantName(vf);
	if (Tcl_ObjSetVar2(interp, a->local, NULL, vn, TCL_LEAVE_ERR_MSG)
		== NULL) {
	    return TypedArgError(interp, a);
	}
	if (vf->type == NULL || IsFlagType(vf->type)) {
	    return TCL_OK;
	}
	if ((vp = UnderKind(vf->type, TCLT_PRODUCT)) != NULL) {
	    /* -command cmd -depth 2 : les champs de la variante, en locales */
	    Tcl_Obj **words = NULL;
	    Tcl_Size nw = 0, k, d;

	    if (ce >= 0) {
		if (sig->opts[ce].nvals == 1) {
		    words = &ov[ce];
		    nw = 1;
		} else {
		    Tcl_ListObjGetElements(NULL, ov[ce], &nw, &words);
		}
	    }
	    for (d = 0, k = 0; d < vp->nfields; d++) {
		const TclTypeField *df = &vp->fields[d];
		Tcl_Obj *v = NULL, *tt, *ln;
		int fl = IsFlagType(df->type), rc;

		if (df->name == NULL) {
		    continue;
		}
		if (Tcl_GetString(df->name)[0] != '-') {
		    if (k < nw) {
			v = words[k];
			Tcl_IncrRefCount(v);
		    }
		    k++;
		} else {
		    for (e = 0; e < sig->nopts; e++) {
			if (sig->opts[e].arg == ai && sig->opts[e].dep == d
				&& sig->opts[e].variant == chosen
				&& ov[e] != NULL) {
			    v = ov[e];
			    Tcl_IncrRefCount(v);
			}
		    }
		}
		if (v == NULL) {
		    if (OptDefault(interp, df, fl, &v) != TCL_OK) {
			return TypedArgError(interp, a);
		    }
		    if (v == NULL) {
			if (Tcl_GetString(df->name)[0] != '-') {
			    return OptErr(interp, "VALUE", Tcl_ObjPrintf(
				    "option \"-%s\" needs a value for \"%s\"",
				    Tcl_GetString(vn),
				    Tcl_GetString(df->name)));
			}
			continue;
		    }
		}
		tt = TypeTextObj(df->type, 2);
		ln = OptLocalName(df->name);
		Tcl_IncrRefCount(ln);
		rc = DeclareLocalTyped(interp, ln, tt, v);
		Tcl_DecrRefCount(ln);
		Tcl_DecrRefCount(tt);
		Tcl_DecrRefCount(v);
		if (rc != TCL_OK) {
		    return TypedArgError(interp, a);
		}
	    }
	    return TCL_OK;
	}
	if (ce >= 0) {
	    /* -command cmd : la locale command */
	    Tcl_Obj *tt = TypeTextObj(vf->type, 2);
	    int rc = DeclareLocalTyped(interp, vn, tt, ov[ce]);

	    Tcl_DecrRefCount(tt);
	    if (rc != TCL_OK) {
		return TypedArgError(interp, a);
	    }
	}
	return TCL_OK;
    }

    /* OPT_GROUP : la valeur du produit, à partir des options données */
    {
	const TclType *gp = a->sub;
	Tcl_Obj **pairs, *content = NULL, *typed;
	Tcl_Size np = 0, g, k;
	int rc = TCL_ERROR;

	pairs = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * 2
		* (gp->nfields + 1));
	for (g = 0; g < gp->nfields; g++) {
	    const TclTypeField *gf = &gp->fields[g];
	    const TclType *gs = UnderKind(gf->type, TCLT_SUM);
	    Tcl_Obj *v = NULL;
	    Tcl_Size gchosen = -1;

	    if (gf->name == NULL) {
		continue;
	    }
	    for (e = 0; e < sig->nopts; e++) {
		OptEntry *oe = &sig->opts[e];
		Tcl_Size vv = -1;

		if (oe->arg != ai || oe->gfield != g || ov[e] == NULL) {
		    continue;
		}
		if (gs != NULL) {
		    vv = oe->byName ? SumVariantByName(gs,
			    Tcl_GetString(ov[e])) : oe->variant;
		    if (gchosen >= 0 && vv >= 0 && vv != gchosen) {
			OptErr(interp, "EXCLUSIVE", Tcl_ObjPrintf(
				"options -%s and -%s are exclusive",
				Tcl_GetString(VariantName(&gs->fields[gchosen])),
				Tcl_GetString(VariantName(&gs->fields[vv]))));
			if (v != NULL) {
			    Tcl_DecrRefCount(v);
			}
			goto groupDone;
		    }
		    if (vv >= 0) {
			gchosen = vv;
		    }
		}
		if (v != NULL) {
		    Tcl_DecrRefCount(v);
		}
		if (gs != NULL && !oe->byName) {
		    const TclTypeField *vf = &gs->fields[oe->variant];

		    if (vf->type == NULL) {
			v = vf->literal;	/* -ascii : le littéral */
		    } else {
			/* -command cmd : la valeur, sa variante nommée */
			Tcl_Obj *lab = Tcl_ObjPrintf("/%s",
				Tcl_GetString(VariantName(vf)));

			Tcl_IncrRefCount(lab);
			v = TclAnnotPush(ov[e], lab);
			Tcl_DecrRefCount(lab);
		    }
		} else {
		    v = ov[e];
		}
		Tcl_IncrRefCount(v);
	    }
	    if (v == NULL && IsFlagType(gf->type) && gf->defval == NULL
		    && gf->defcmd == NULL) {
		v = Tcl_NewWideIntObj(0);
		Tcl_IncrRefCount(v);
	    }
	    if (v != NULL) {
		pairs[np] = gf->name;
		Tcl_IncrRefCount(pairs[np]);
		pairs[np + 1] = v;
		np += 2;
	    }
	}
	if (TclBuildProductNamed(interp, (TclType *) gp, np, pairs, &content)
		!= TCL_OK) {
	    TypedArgError(interp, a);
	    goto groupDone;
	}
	Tcl_IncrRefCount(content);
	typed = TclNewAnnotated(interp, a->tp, -1, content);
	Tcl_DecrRefCount(content);
	Tcl_IncrRefCount(typed);
	if (TclTypedVarDeclare(interp, a->local, typed) == NULL) {
	    Tcl_DecrRefCount(typed);
	    TypedArgError(interp, a);
	    goto groupDone;
	}
	Tcl_DecrRefCount(typed);
	rc = TCL_OK;

      groupDone:
	for (k = 0; k < np; k++) {
	    Tcl_DecrRefCount(pairs[k]);
	}
	Tcl_Free(pairs);
	return rc;
    }
}

/*
 * À l'appel (InitArgsAndLocals, le cadre de la procédure poussé, ses locales
 * prêtes) : la liste d'arguments a été rangée dans « args » (la seule
 * locale formelle) ; les options, puis les champs, sont liés.
 */
/* 13 décembre : l'espace de noms où un verbe se qualifie pendant la liaison
 * des arguments d'une procédure typée : celui de l'appelant (qui l'écrit),
 * pas celui de la procédure */
typedef struct { Tcl_Namespace *ns; } VerbNsTSD;
static Tcl_ThreadDataKey verbNsKey;

static Tcl_Namespace *
VerbNamespace(Tcl_Interp *interp)
{
    VerbNsTSD *t = (VerbNsTSD *) Tcl_GetThreadData(&verbNsKey,
	    sizeof(VerbNsTSD));

    return (t->ns != NULL) ? t->ns : Tcl_GetCurrentNamespace(interp);
}

static int TypedProcBindInner(Tcl_Interp *interp, void *sigv,
	Tcl_Size skip);

int
TclTypedProcBind(Tcl_Interp *interp, void *sigv, Tcl_Size skip)
{
    Interp *iPtr = (Interp *) interp;
    VerbNsTSD *t = (VerbNsTSD *) Tcl_GetThreadData(&verbNsKey,
	    sizeof(VerbNsTSD));
    Tcl_Namespace *saved = t->ns;
    CallFrame *caller = iPtr->varFramePtr->callerVarPtr;
    int rc;

    t->ns = (Tcl_Namespace *) ((caller != NULL) ? caller->nsPtr
	    : iPtr->globalNsPtr);
    rc = TypedProcBindInner(interp, sigv, skip);
    t->ns = saved;
    return rc;
}

static int
TypedProcBindInner(Tcl_Interp *interp, void *sigv, Tcl_Size skip)
{
    Interp *iPtr = (Interp *) interp;
    CallFrame *framePtr = iPtr->varFramePtr;
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size objc = framePtr->objc - skip, i = 0, k = 0, j;
    Tcl_Size nf = sig->npos;
    Tcl_Obj *const *objv = framePtr->objv + skip;
    Tcl_Obj **vals, **ov = NULL, *restList = NULL;
    Tcl_Obj *valsBuf[8], *ovBuf[16];
    int seenLabel = 0, rc = TCL_ERROR;
    Tcl_Size restField = sig->rest ? sig->n - 1 : -1;

    if (sig->n < 0) {
	return TCL_OK;			/* seulement un type de retour */
    }
    /* la locale « args » qui a reçu les mots : défaite */
    if (framePtr->numCompiledLocals > 0) {
	Var *av = framePtr->compiledLocals;

	if (av->value.objPtr != NULL && !TclIsVarLink(av)) {
	    Tcl_DecrRefCount(av->value.objPtr);
	}
	av->value.objPtr = NULL;
	av->flags = 0;
    }
    vals = (nf + 1 <= 8) ? valsBuf
	    : (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (nf + 1));
    memset(vals, 0, sizeof(Tcl_Obj *) * (nf + 1));
    if (sig->rest) {
	restList = Tcl_NewListObj(0, NULL);
	Tcl_IncrRefCount(restList);
    }

    /* v16q : les options, au début */
    if (sig->nopts > 0) {
	ov = (sig->nopts <= 16) ? ovBuf
		: (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * sig->nopts);
	memset(ov, 0, sizeof(Tcl_Obj *) * sig->nopts);
	while (i < objc) {
	    Tcl_Size wl, e;
	    const char *w = Tcl_GetStringFromObj(objv[i], &wl);
	    int ambig;
	    OptEntry *oe;
	    Tcl_Obj *v;

	    if (wl < 2 || w[0] != '-') {
		break;
	    }
	    if (wl == 2 && w[1] == '-') {
		i++;			/* -- : fin des options */
		break;
	    }
	    e = FindOpt(sig, w, wl, &ambig);
	    if (e < 0) {
		double d;

		if (!ambig && Tcl_GetDoubleFromObj(NULL, objv[i], &d)
			== TCL_OK) {
		    break;		/* -5 : un argument */
		}
		OptErr(interp, ambig ? "AMBIGUOUS" : "OPTION", Tcl_ObjPrintf(
			"%s option \"%s\": must be %s", ambig ? "ambiguous"
			: "bad", w, Tcl_GetString(sig->optList)));
		goto done;
	    }
	    oe = &sig->opts[e];
	    if (objc - i - 1 < oe->nvals) {
		OptErr(interp, "VALUE", oe->nvals == 1
			? Tcl_ObjPrintf("option \"%s\" needs a value",
			    Tcl_GetString(oe->opt))
			: Tcl_ObjPrintf("option \"%s\" needs %d values",
			    Tcl_GetString(oe->opt), oe->nvals));
		goto done;
	    }
	    if (oe->nvals == 0) {
		v = Tcl_NewWideIntObj(1);
	    } else if (oe->nvals == 1) {
		v = objv[i + 1];
	    } else {
		v = Tcl_NewListObj(oe->nvals, objv + i + 1);
	    }
	    Tcl_IncrRefCount(v);
	    if (ov[e] != NULL) {
		Tcl_DecrRefCount(ov[e]);	/* la dernière l'emporte */
	    }
	    ov[e] = v;
	    i += 1 + oe->nvals;
	}
    }

    if (sig->vpos >= 0) {
	/*
	 * v16y : un champ variadique {T}nom... . Les champs d'avant se
	 * remplissent de gauche à droite (un défaut ne prend un mot que s'il
	 * en reste assez), ceux d'après depuis la fin (TIP 288) ; le milieu
	 * va au champ variadique, par groupes de « group » mots.
	 */
	Tcl_Size n = objc - i, vp = sig->vpos, na = nf - vp - 1;
	Tcl_Size avail = n - na, reqLeft = 0, used = 0, vw, g;
	TypedArg *va = &sig->a[sig->pos[vp]];
	Tcl_Obj *lst;

	for (j = 0; j < vp; j++) {
	    TypedArg *b = &sig->a[sig->pos[j]];

	    if (!(b->defval || b->defcmd || b->allDefault)) {
		reqLeft++;
	    }
	}
	if (avail < reqLeft + va->vmin * va->group) {
	    TypedArgsWrong(interp, sig, framePtr, skip);
	    goto done;
	}
	for (j = 0; j < vp; j++) {
	    TypedArg *b = &sig->a[sig->pos[j]];

	    if (!(b->defval || b->defcmd || b->allDefault)) {
		reqLeft--;
	    } else if (avail - used - reqLeft - va->vmin * va->group < 1) {
		continue;			/* son défaut */
	    }
	    vals[j] = objv[i + used++];
	    Tcl_IncrRefCount(vals[j]);
	}
	vw = avail - used;
	if (vw % va->group != 0) {
	    TypedArgsWrong(interp, sig, framePtr, skip);
	    goto done;
	}
	for (j = 0; j < na; j++) {
	    vals[vp + 1 + j] = objv[i + avail + j];
	    Tcl_IncrRefCount(vals[vp + 1 + j]);
	}
	if (vw > 0 || va->vmin) {
	    lst = Tcl_NewListObj(0, NULL);
	    for (g = 0; g < vw; g += va->group) {
		Tcl_ListObjAppendElement(NULL, lst, va->group == 1
			? objv[i + used + g]
			: Tcl_NewListObj(va->group, objv + i + used + g));
	    }
	    vals[vp] = lst;
	    Tcl_IncrRefCount(lst);
	}				/* sinon : son défaut */
	i = objc;
    }

    for (; i < objc; i++) {
	Tcl_Obj *arg = objv[i], *lab = NULL, *val = arg;
	Tcl_Size fi = -1;

	if (TclIsAnnotated(arg)) {
	    lab = TclAnnotLabelOf(arg);
	}
	if (lab != NULL) {
	    Tcl_Size ll;
	    const char *lt = Tcl_GetStringFromObj(lab, &ll);

	    for (j = 0; j < nf; j++) {
		Tcl_Size nl;
		const char *nt = Tcl_GetStringFromObj(
			sig->a[sig->pos[j]].name, &nl);

		if (nl == ll - 1 && memcmp(nt, lt + 1, nl) == 0) {
		    fi = j;
		    break;
		}
	    }
	    if (fi >= 0) {
		Tcl_Obj *top = NULL, *popped = TclAnnotPopTop(arg, &top);

		if (popped != NULL && top != NULL
			&& strcmp(Tcl_GetString(top), lt) == 0) {
		    val = popped;
		} else if (popped != NULL) {
		    TclDiscard(popped);
		}
	    }
	    if (fi < 0 && !seenLabel && LabelForSum(interp, sig,
		    (k < nf) ? sig->pos[k] : restField) == 0) {
		/* ni un champ, ni la variante d'une somme */
		Tcl_Obj *msg = Tcl_ObjPrintf("unknown argument label {%s}: "
			"must be ", lt);

		for (j = 0; j < nf; j++) {
		    Tcl_AppendStringsToObj(msg, j == 0 ? "" : j == nf - 1
			    ? " or " : ", ",
			    Tcl_GetString(sig->a[sig->pos[j]].name),
			    ":", (char *) NULL);
		}
		Tcl_SetObjResult(interp, msg);
		Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
		Tcl_DecrRefCount(lab);
		goto done;
	    }
	    Tcl_DecrRefCount(lab);
	}
	if (fi >= 0) {
	    if (vals[fi] != NULL) {
		if (val != arg) {
		    TclDiscard(val);
		}
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"argument \"%s\" given twice",
			Tcl_GetString(sig->a[sig->pos[fi]].name)));
		Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
		goto done;
	    }
	    vals[fi] = val;
	    Tcl_IncrRefCount(val);
	    seenLabel = 1;
	} else if (seenLabel) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "positional argument \"%s\" after labelled arguments",
		    Tcl_GetString(arg)));
	    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
	    goto done;
	} else if (k < nf) {
	    vals[k++] = arg;
	    Tcl_IncrRefCount(arg);
	} else if (restList != NULL) {
	    Tcl_ListObjAppendElement(NULL, restList, arg);
	} else {
	    TypedArgsWrong(interp, sig, framePtr, skip);
	    goto done;
	}
    }

    /*
     * Les options d'abord : un défaut [cmd] d'un argument peut les lire.
     * v16y : une option absente à défaut calculé vient après les arguments
     * (son défaut peut les lire, -fin ?= [llength $l]).
     */
    for (j = 0; j < sig->n; j++) {
	if (sig->a[j].optKind != OPT_NONE && !OptDeferred(sig, j, ov)
		&& BindOption(interp, sig, j, ov) != TCL_OK) {
	    goto done;
	}
    }
    for (j = 0; j < nf; j++) {
	TypedArg *a = &sig->a[sig->pos[j]];
	Tcl_Obj *v = vals[j];

	if (v == NULL) {
	    if (a->defval != NULL) {
		v = a->defval;
	    } else if (a->defcmd != NULL) {
		if (Tcl_EvalObjEx(interp, a->defcmd, 0) != TCL_OK) {
		    TypedArgError(interp, a);
		    goto done;
		}
		v = Tcl_GetObjResult(interp);
	    } else if (a->allDefault) {
		/* {{T}x ?= 0; {T}y ?= 0}dp absent : la valeur des défauts */
		Tcl_Obj *content = NULL;

		if (TclBuildProductNamed(interp,
			(TclType *) UnderKind(a->tp, TCLT_PRODUCT), 0, NULL,
			&content) != TCL_OK) {
		    TypedArgError(interp, a);
		    goto done;
		}
		Tcl_IncrRefCount(content);
		v = TclNewAnnotated(interp, a->tp, -1, content);
		Tcl_DecrRefCount(content);
	    } else if (!seenLabel) {
		TypedArgsWrong(interp, sig, framePtr, skip);
		goto done;
	    } else {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"missing argument \"%s\"", Tcl_GetString(a->name)));
		Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
		goto done;
	    }
	    vals[j] = v;
	    Tcl_IncrRefCount(v);
	}
	if (a->isVar) {
	    /* {var.T}n : n est la variable de l'appelant */
	    if (BindVarArg(interp, a, v) != TCL_OK) {
		goto done;
	    }
	    continue;
	}
	if (DeclareField(interp, a, v) != TCL_OK) {
	    TypedArgError(interp, a);
	    goto done;
	}
    }
    if (restList != NULL && sig->restDict) {
	Tcl_Size rn;

	Tcl_ListObjLength(NULL, restList, &rn);
	if (rn % 2) {
	    /* 17 déc. : {dict.T}args prend des paires */
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("wrong # args: should be"
		    " \"%s %s\" (args takes key value pairs)",
		    Tcl_GetString(objv[-1]), Tcl_GetString(sig->usage)));
	    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
	    goto done;
	}
    }
    if (restList != NULL) {
	TypedArg *a = &sig->a[restField];
	Tcl_Obj *restVal = restList, **rv;
	Tcl_Size rn, ri;

	/* 7 décembre : les mots de args variadique sont des arguments de
	 * constructeur (chacun lit son étiquette, {/l}[list …] pour une liste
	 * de sommes), comme dans set {list.T}x a b c. */
	Tcl_ListObjGetElements(NULL, restList, &rn, &rv);
	for (ri = 0; ri < rn && !TclIsAnnotated(rv[ri]); ri++) {
	}
	if (ri < rn) {
	    TclType *rt = TclAnnotTypeOf(interp, a->typeText);

	    if (rt != NULL && UnderKind(rt, TCLT_LIST) != NULL) {
		if (TclTypedBuildArgs(interp, rt, rn, rv, &restVal) != TCL_OK) {
		    TypedArgError(interp, a);
		    goto done;
		}
		Tcl_IncrRefCount(restVal);
	    }
	}
	if (DeclareField(interp, a, restVal) != TCL_OK) {
	    if (restVal != restList) {
		Tcl_DecrRefCount(restVal);
	    }
	    TypedArgError(interp, a);
	    goto done;
	}
	if (restVal != restList) {
	    Tcl_DecrRefCount(restVal);
	}
    }
    for (j = 0; j < sig->n; j++) {
	if (sig->a[j].optKind != OPT_NONE && OptDeferred(sig, j, ov)
		&& BindOption(interp, sig, j, ov) != TCL_OK) {
	    goto done;
	}
    }
    Tcl_ResetResult(interp);
    rc = TCL_OK;

  done:
    for (j = 0; j < nf; j++) {
	if (vals[j] != NULL) {
	    Tcl_DecrRefCount(vals[j]);
	}
    }
    if (ov != NULL) {
	for (j = 0; j < sig->nopts; j++) {
	    if (ov[j] != NULL) {
		Tcl_DecrRefCount(ov[j]);
	    }
	}
	if (ov != ovBuf) {
	    Tcl_Free(ov);
	}
    }
    if (vals != valsBuf) {
	Tcl_Free(vals);
    }
    if (restList != NULL) {
	Tcl_DecrRefCount(restList);
    }
    return rc;
}

/* Le résultat casté, rendu tel quel, ou déplié ({*}T, {**}T). */
void
TclTypeSetRet(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Obj *out)
{
    if (sig->unfold == 0) {
	Tcl_SetObjResult(interp, out);
	return;
    }
    Tcl_IncrRefCount(out);
    Tcl_SetObjResult(interp, Unfold(out, sig->unfold));
    Tcl_DecrRefCount(out);
}

/* Un « return » réussi devient une erreur : ses options sont oubliées. */
static void
ResetReturn(Tcl_Interp *interp, int result)
{
    if (result == TCL_RETURN) {
	Tcl_Obj *opts = Tcl_NewObj();

	Tcl_IncrRefCount(opts);
	(void) Tcl_SetReturnOptions(interp, opts);
	Tcl_DecrRefCount(opts);
    }
}

/*
 * À la sortie du corps (TEBC, avant l'expiration des annotations du corps) :
 * le résultat d'un retour normal est casté au type de retour. Les notes du
 * résultat expirent d'abord ({T}$x reste local) ; une étiquette {/v} en
 * attente choisit la variante d'une somme.
 */
int
TclTypedProcReturn(Tcl_Interp *interp, void *sigv, int result)
{
    Interp *iPtr = (Interp *) interp;
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Obj *res, *lab = NULL, *base, *pushed, *out = NULL;
    int rc;

    if (sig == NULL || sig->retText == NULL
	    || iPtr->varFramePtr->tailcallPtr != NULL) {
	return result;			/* tailcall : le résultat viendra après */
    }
    if (!(result == TCL_OK || (result == TCL_RETURN
	    && iPtr->returnLevel == 1 && iPtr->returnCode == TCL_OK))) {
	return result;
    }
    res = Tcl_GetObjResult(interp);
    if (!TclIsAnnotated(res)) {
	/* v16s : un produit de scalaires rendu en liste nue ( $x, $y ) :
	 * ses champs vérifiés un à un ; {*}T le rend tel quel */
	size_t uid, gen = 0;		/* (initialisé : -Wmaybe-uninitialized sous MinGW) */
	TclType *rt;
	Tcl_Obj *q;

	(void) TclTypesGeneration(interp, &uid, &gen);
	if (sig->retTp == NULL || sig->retGen != gen) {
	    sig->retTp = TclAnnotTypeOf(interp, sig->retText);
	    sig->retGen = gen;
	}
	rt = sig->retTp;
	if (rt != NULL && rt->kind == TCLT_PRODUCT) {
	    if (sig->unfold == 1) {
		Tcl_Obj *plain = TclTypeScalarProductPlain(rt, res);

		if (plain != NULL) {
		    if (plain != res) {
			Tcl_SetObjResult(interp, plain);
		    }
		    return result;	/* la forme dépliée */
		}
	    } else if ((q = TclTypeScalarProductQuick(interp, rt, res)) != NULL) {
		TclTypeSetRet(interp, sig, q);
		return result;
	    }
	}
    }
    if (TclIsAnnotated(res) && TclAnnotIsSettled(res)) {
	/* déjà du type de retour (return $p, p typée) : rien à faire */
	TclType *rt = TclAnnotTypeOf(interp, sig->retText), *vt = NULL;

	if (rt != NULL && TclAnnotInfo(res, NULL, &vt, NULL, NULL) == 1
		&& vt == rt) {
	    TclTypeSetRet(interp, sig, res);
	    return result;
	}
    }
    Tcl_IncrRefCount(res);
    if (TclIsAnnotated(res)) {
	if (TclAnnotCheckOldLabel(interp, res) != TCL_OK) {
	    Tcl_Obj *msg = Tcl_GetObjResult(interp);

	    Tcl_IncrRefCount(msg);
	    ResetReturn(interp, result);
	    Tcl_SetObjResult(interp, msg);
	    Tcl_DecrRefCount(msg);
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "OLDLABEL", (char *) NULL);
	    Tcl_DecrRefCount(res);
	    return TCL_ERROR;
	}
	lab = TclAnnotLabelOf(res);
	TclAnnotExpire(interp, res);
    }
    if (lab == NULL) {
	/* le cas courant : une valeur sans étiquette (cast direct) */
	if (TclAnnotCastText(interp, sig->retText, res, &out) == TCL_OK) {
	    TclTypeSetRet(interp, sig, out);
	    Tcl_DecrRefCount(res);
	    return result;
	}
	pushed = NULL;
	base = NULL;
	goto failed;
    }
    {
	/* {/v} : v doit être une variante du type de retour, une somme */
	TclType *rt = TclAnnotTypeOf(interp, sig->retText);
	Tcl_Size ll;
	const char *lt = Tcl_GetStringFromObj(lab, &ll);
	char *vn = (char *) Tcl_Alloc(ll);

	memcpy(vn, lt + 1, ll - 1);	/* {/v} : le nom suit la barre */
	vn[ll - 1] = '\0';
	if (strchr(vn, '/') != NULL) {
	    *strchr(vn, '/') = '\0';	/* v18b : {/v/w}, la variante v */
	}
	while (rt != NULL && rt->kind != TCLT_SUM && rt->under != NULL) {
	    rt = rt->under;
	}
	if (rt == NULL || rt->kind != TCLT_SUM) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("label {%s} on a return "
		    "value: the return type %s is not a sum", lt,
		    Tcl_GetString(sig->retText)));
	} else if (TclTypeFieldIndex(rt, vn) < 0) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("label {%s} on a return "
		    "value: %s has no variant \"%s\"", lt,
		    Tcl_GetString(sig->retText), vn));
	} else {
	    rt = NULL;			/* bonne étiquette */
	}
	Tcl_Free(vn);
	if (rt != NULL) {
	    Tcl_Obj *msg = Tcl_GetObjResult(interp);

	    Tcl_IncrRefCount(msg);
	    ResetReturn(interp, result);
	    Tcl_SetObjResult(interp, msg);
	    Tcl_DecrRefCount(msg);
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "LABEL", (char *) NULL);
	    pushed = NULL;
	    base = NULL;
	    result = TCL_ERROR;
	    goto cleanup;
	}
    }
    base = TclAnnotPush(res, lab);
    Tcl_IncrRefCount(base);
    pushed = TclAnnotPush(base, sig->retText);
    Tcl_IncrRefCount(pushed);
    rc = TclAnnotSettle(interp, pushed, NULL, 0, &out);
    if (rc == TCL_OK) {
	if (out != pushed && TclAnnotHasFresh(out)) {
	    /* ce que le réglage n'a pas lu (l'étiquette en double d'un mot)
	     * ne passe pas le retour : rien n'expire plus après (TIP 1
	     * § 3.8) ; l'objet est neuf */
	    TclAnnotExpire(interp, out);
	}
	TclTypeSetRet(interp, sig, out);
    } else {
	Tcl_Obj *msg;

      failed:
	msg = Tcl_ObjPrintf("return value {%s}: ",
		Tcl_GetString(sig->retText));

	Tcl_AppendObjToObj(msg, Tcl_GetObjResult(interp));
	Tcl_IncrRefCount(msg);
	{
	    Tcl_Obj *code = Tcl_GetReturnOptions(interp, TCL_ERROR), *ec = NULL,
		    *k = Tcl_NewStringObj("-errorcode", -1);

	    Tcl_IncrRefCount(code);
	    Tcl_IncrRefCount(k);
	    Tcl_DictObjGet(NULL, code, k, &ec);
	    if (ec != NULL) {
		Tcl_IncrRefCount(ec);
	    }
	    ResetReturn(interp, result);
	    Tcl_SetObjResult(interp, msg);
	    if (ec != NULL) {
		Tcl_SetObjErrorCode(interp, ec);
		Tcl_DecrRefCount(ec);
	    }
	    Tcl_DecrRefCount(k);
	    Tcl_DecrRefCount(code);
	}
	Tcl_DecrRefCount(msg);
	result = TCL_ERROR;
    }
  cleanup:
    if (pushed != NULL) {
	Tcl_DecrRefCount(pushed);
    }
    if (base != NULL) {
	Tcl_DecrRefCount(base);
    }
    if (lab != NULL) {
	Tcl_DecrRefCount(lab);
    }
    Tcl_DecrRefCount(res);
    return result;
}

/* type proc NOM : la signature (dict : args, return). */
int
TclTypeProcCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Proc *procPtr;
    TclTypedSig *sig;
    Tcl_Obj *d;

    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "procName");
	return TCL_ERROR;
    }
    procPtr = TclFindProc((Interp *) interp, Tcl_GetString(objv[2]));
    if (procPtr == NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("\"%s\" isn't a procedure",
		Tcl_GetString(objv[2])));
	Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "PROCEDURE",
		Tcl_GetString(objv[2]), (char *) NULL);
	return TCL_ERROR;
    }
    sig = (TclTypedSig *) procPtr->typedSig;
    d = Tcl_NewDictObj();
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("args", 4),
	    (sig != NULL && sig->argsText != NULL) ? sig->argsText
	    : Tcl_NewObj());
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("return", 6),
	    (sig != NULL && sig->retText != NULL) ? Tcl_ObjPrintf("%s%s",
	    sig->unfold == 2 ? "{**}" : sig->unfold == 1 ? "{*}" : "",
	    Tcl_GetString(sig->retText)) : Tcl_NewObj());
    /* v16z : le produit des valeurs d'un appel (type call) */
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("record", 6),
	    SigRecord(interp, procPtr, 0, NULL));
    Tcl_SetObjResult(interp, d);
    return TCL_OK;
}

/*
 * v16z : type call ?TYPE? -- l'appel courant, comme une valeur (l'appel
 * réifié). Une signature est un produit : les arguments liés d'un appel en
 * sont une valeur.
 *
 *  - Sans TYPE : le produit « enregistrement » de la signature. Chaque champ
 *    y est sous le nom de sa locale (-mode : mode), avec son type ; un champ
 *    variadique {T}nom... y est un list.T, un lien {var.T}n la valeur de la
 *    variable (T). Un champ sans valeur à cet appel (option absente sans
 *    défaut, lien vers une variable qui n'existe pas) n'y est pas. Pour une
 *    procédure classique : {any}a pour chaque argument, {list}args.
 *  - Avec TYPE (un produit) : chaque champ de TYPE prend la variable locale
 *    de même nom ; un champ sans variable prend le défaut de TYPE.
 *
 * SigRecord rend le texte du produit (les champs dans l'ordre de la
 * signature) et, si frame != NULL, les paires nom/valeur de l'appel.
 */

/* La valeur d'une option exclusive : la variante choisie (un littéral), ou
 * « variante charge ». NULL : aucune. */
static Tcl_Obj *
ExclValue(Tcl_Interp *interp, TypedArg *a)
{
    const TclType *sum = a->sub, *vp;
    Tcl_Obj *vn = Tcl_ObjGetVar2(interp, a->local, NULL, 0), *l, *pay;
    Tcl_Size v, d, np = 0;

    if (vn == NULL || sum == NULL) {
	return NULL;
    }
    v = SumVariantByName(sum, Tcl_GetString(vn));
    if (v < 0) {
	return NULL;
    }
    if (sum->fields[v].type == NULL || IsFlagType(sum->fields[v].type)) {
	return vn;
    }
    if ((vp = UnderKind(sum->fields[v].type, TCLT_PRODUCT)) != NULL) {
	/* une variante produit : ses champs sont des locales */
	Tcl_Obj **pairs = (Tcl_Obj **) Tcl_Alloc(
		(2 * vp->nfields + 1) * sizeof(Tcl_Obj *));
	Tcl_Obj *content = NULL;

	for (d = 0; d < vp->nfields; d++) {
	    Tcl_Obj *fv, *ln;

	    if (vp->fields[d].name == NULL) {
		continue;
	    }
	    ln = OptLocalName(vp->fields[d].name);
	    Tcl_IncrRefCount(ln);
	    fv = Tcl_ObjGetVar2(interp, ln, NULL, 0);
	    Tcl_DecrRefCount(ln);
	    if (fv != NULL) {
		pairs[np++] = vp->fields[d].name;
		pairs[np++] = fv;
	    }
	}
	if (TclBuildProductNamed(interp, (TclType *) vp, np, pairs, &content)
		!= TCL_OK) {
	    Tcl_Free(pairs);
	    Tcl_ResetResult(interp);
	    return NULL;
	}
	Tcl_Free(pairs);
	pay = content;
    } else {
	pay = Tcl_ObjGetVar2(interp, VariantName(&sum->fields[v]), NULL, 0);
	if (pay == NULL) {
	    return NULL;
	}
    }
    l = Tcl_NewListObj(0, NULL);
    Tcl_ListObjAppendElement(NULL, l, vn);
    Tcl_ListObjAppendElement(NULL, l, pay);
    return l;
}

static Tcl_Obj *
SigRecord(Tcl_Interp *interp, Proc *procPtr, int call, Tcl_Obj *pairs)
{
    TclTypedSig *sig = (TclTypedSig *) procPtr->typedSig;
    Tcl_Obj *rec = Tcl_NewObj();
    Tcl_Size i;
    int first = 1;

#define REC_FIELD(T, N) do {						\
	Tcl_AppendPrintfToObj(rec, "%s{%s}%s", first ? "" : "; ", (T),	\
		Tcl_GetString(N));					\
	first = 0;							\
    } while (0)

    if (sig == NULL || sig->n < 0) {
	CompiledLocal *lp = procPtr->firstLocalPtr;
	Tcl_Size k;

	for (k = 0; lp != NULL && k < procPtr->numArgs;
		k++, lp = lp->nextPtr) {
	    Tcl_Obj *nm = Tcl_NewStringObj(lp->name, lp->nameLength), *v;
	    int rest = (k == procPtr->numArgs - 1 && lp->flags & VAR_IS_ARGS);

	    Tcl_IncrRefCount(nm);
	    v = call ? Tcl_ObjGetVar2(interp, nm, NULL, 0) : NULL;
	    if (!call || v != NULL) {
		REC_FIELD(rest ? "list" : "any", nm);
		if (v != NULL) {
		    Tcl_ListObjAppendElement(NULL, pairs, nm);
		    Tcl_ListObjAppendElement(NULL, pairs, v);
		}
	    }
	    Tcl_DecrRefCount(nm);
	}
	return rec;
    }
    for (i = 0; i < sig->n; i++) {
	TypedArg *a = &sig->a[i];
	Tcl_Obj *v = NULL;
	char *tt;

	if (a->isVar) {
	    tt = a->varElem != NULL ? Tcl_GetString(a->varElem) : (char *) "any";
	} else {
	    tt = Tcl_GetString(a->typeText);
	}
	if (call) {
	    v = (a->optKind == OPT_EXCL) ? ExclValue(interp, a)
		    : Tcl_ObjGetVar2(interp, a->local, NULL, 0);
	    if (v == NULL) {
		continue;		/* sans valeur à cet appel */
	    }
	}
	REC_FIELD(tt, a->local);	/* {T}args... : typeText est list.T */
	if (v != NULL) {
	    Tcl_ListObjAppendElement(NULL, pairs, a->local);
	    Tcl_ListObjAppendElement(NULL, pairs, v);
	}
    }
#undef REC_FIELD
    return rec;
}

int
TclTypeCallCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Interp *iPtr = (Interp *) interp;
    CallFrame *framePtr = iPtr->varFramePtr;
    Tcl_Obj *pairs, *rec = NULL, *content = NULL, *res, **pv;
    TclType *tp;
    Tcl_Size np, i;
    int rc = TCL_ERROR;

    if (objc > 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "?type?");
	return TCL_ERROR;
    }
    if (framePtr == NULL || !(framePtr->isProcCallFrame & FRAME_IS_PROC)
	    || framePtr->procPtr == NULL) {
	ERR(interp, "CALL", "type call: not called from a procedure");
	return TCL_ERROR;
    }
    pairs = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(pairs);
    if (objc == 3) {
	/* les champs de TYPE, pris dans les locales de même nom */
	Tcl_Size tl;
	const char *tt = Tcl_GetStringFromObj(objv[2], &tl);

	tp = TclTypeParse(interp, tt, tl);
	if (tp == NULL) {
	    goto done;
	}
	if (UnderKind(tp, TCLT_PRODUCT) == NULL) {
	    ERR(interp, "CALL", "type call: %s is not a product", tp->name);
	    goto done;
	}
	{
	    const TclType *pp = UnderKind(tp, TCLT_PRODUCT);

	    for (i = 0; i < pp->nfields; i++) {
		Tcl_Obj *v;

		if (pp->fields[i].name == NULL) {
		    continue;
		}
		v = Tcl_ObjGetVar2(interp, pp->fields[i].name, NULL, 0);
		if (v != NULL) {
		    Tcl_ListObjAppendElement(NULL, pairs, pp->fields[i].name);
		    Tcl_ListObjAppendElement(NULL, pairs, v);
		}
	    }
	}
    } else {
	rec = SigRecord(interp, framePtr->procPtr, 1, pairs);
	Tcl_IncrRefCount(rec);
	if (Tcl_GetCharLength(rec) == 0) {
	    /* aucun argument : un produit vide n'existe pas */
	    Tcl_SetObjResult(interp, Tcl_NewObj());
	    rc = TCL_OK;
	    goto done;
	}
	{
	    Tcl_Size rl;
	    const char *rt = Tcl_GetStringFromObj(rec, &rl);

	    tp = TclTypeParse(interp, rt, rl);
	}
	if (tp == NULL) {
	    goto done;
	}
    }
    Tcl_ListObjGetElements(NULL, pairs, &np, &pv);
    if (TclBuildProductNamed(interp, tp, np, pv, &content) != TCL_OK) {
	goto done;
    }
    Tcl_IncrRefCount(content);
    res = TclNewAnnotated(interp, tp, -1, content);
    Tcl_DecrRefCount(content);
    Tcl_SetObjResult(interp, res);
    rc = TCL_OK;

  done:
    Tcl_DecrRefCount(pairs);
    if (rec != NULL) {
	Tcl_DecrRefCount(rec);
    }
    return rc;
}

/* info args / info default d'une procédure typée : les champs. NULL, -1 :
 * liste d'arguments classique. */
Tcl_Obj *
TclTypedSigArgNames(void *sigv)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Obj *l;
    Tcl_Size i;

    if (sig == NULL || sig->n < 0) {
	return NULL;
    }
    l = Tcl_NewListObj(0, NULL);
    for (i = 0; i < sig->n; i++) {
	Tcl_ListObjAppendElement(NULL, l, sig->a[i].name);
    }
    return l;
}

/* 1 : le champ a un défaut (*defPtr, ou le texte [cmd]) ; 0 : non ; -1 : pas
 * un champ ; -2 : liste classique. */
int
TclTypedSigDefault(void *sigv, const char *name, Tcl_Obj **defPtr)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size i;

    if (sig == NULL || sig->n < 0) {
	return -2;
    }
    for (i = 0; i < sig->n; i++) {
	if (strcmp(Tcl_GetString(sig->a[i].name), name) == 0) {
	    if (sig->a[i].defval != NULL) {
		*defPtr = sig->a[i].defval;
		return 1;
	    }
	    if (sig->a[i].defcmd != NULL) {
		*defPtr = Tcl_ObjPrintf("[%s]",
			Tcl_GetString(sig->a[i].defcmd));
		return 1;
	    }
	    if (sig->a[i].isFlag) {
		*defPtr = Tcl_NewWideIntObj(0);	/* un drapeau absent : 0 */
		return 1;
	    }
	    return 0;
	}
    }
    return -1;
}

/* v16s : les noms des variables locales des champs (pour qu'elles soient
 * des locales compilées : tclProc.c, AddTypedLocals). */
Tcl_Size
TclTypedSigLocals(void *sigv, Tcl_Obj ***namesPtr)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size i;

    if (sig == NULL || sig->n <= 0) {
	*namesPtr = NULL;
	return 0;
    }
    if (sig->locals == NULL) {
	sig->locals = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * sig->n);
	for (i = 0; i < sig->n; i++) {
	    sig->locals[i] = sig->a[i].local;
	}
    }
    *namesPtr = sig->locals;
    return sig->n;
}

/* v16s : la signature lie elle-même les mots (liste typée) : InitArgsAndLocals
 * n'a pas à faire la liste « args ». */
int
TclTypedSigTakesWords(void *sigv)
{
    return sigv != NULL && ((TclTypedSig *) sigv)->n >= 0;
}

/* --------------------------------------------------------------------
 * 7 décembre : le script structuré. Une valeur de type script (une liste
 * de commandes, la somme command : {list}l, {string}s, {string}e) est
 * évaluée commande par commande, sans repasser par la chaîne :
 *   l  une commande déjà construite : Tcl_EvalObjv sur ses mots (les objets
 *      passent intacts, annotations comprises) ;
 *   s  un morceau de script ordinaire, analysé à l'exécution ;
 *   e  une expression (affectation comprise), évaluée par expr (compilée
 *      une fois, gardée dans l'objet).
 * Sa chaîne est le texte des commandes, une par ligne : relue, elle redonne
 * les mêmes commandes et les mêmes annotations.
 * -------------------------------------------------------------------- */

/* Le contenu nu d'une valeur (sous ses enveloppes). */
static Tcl_Obj *
ScriptBare(Tcl_Obj *o)
{
    while (o->typePtr == &tclTypedObjType
	    || o->typePtr == &tclAnnotatedObjType) {
	o = TCL_ANNOT_V(o);
    }
    return o;
}

int
TclTypedIsScript(Tcl_Obj *o)
{
    TclType *tp = NULL;

    if (TclAnnotInfo(o, NULL, &tp, NULL, NULL) != 1 || tp == NULL) {
	return 0;
    }
    return tp->reserved == TCLT_RESERVED_SCRIPT;
}

/* 13 décembre : une valeur de type command (une commande seule, /l /s /e) :
 * évaluée comme un script d'une commande, sans passer par sa chaîne (une
 * commande /l garde les têtes de ses mots). */
int
TclTypedIsCommand(Tcl_Obj *o)
{
    TclType *tp = NULL;
    const TclType *root;

    if (TclAnnotInfo(o, NULL, &tp, NULL, NULL) != 1 || tp == NULL) {
	return 0;
    }
    root = TclTypeSumRoot(tp);
    return root != NULL && root->kind == TCLT_SUM && root->reserved == 1
	    && (strcmp(root->name, "command") == 0
		|| strcmp(root->name, "::command") == 0);
}

/* 13 décembre : une valeur du type réservé expr (une variante comprise) */
int
TclTypedIsExpr(Tcl_Obj *o)
{
    TclType *tp = NULL;
    const TclType *root;

    if (TclAnnotInfo(o, NULL, &tp, NULL, NULL) != 1 || tp == NULL) {
	return 0;
    }
    root = TclTypeSumRoot(tp);
    return root != NULL && root->kind == TCLT_SUM
	    && root->reserved == TCLT_RESERVED_EXPR;
}

/* La commande n de la liste des commandes : sa variante (son nom) et son
 * contenu. 0 si elle ne se lit pas. */
static int
ScriptCommand(const TclType *cmdT, Tcl_Obj *e, const char **kindPtr,
	Tcl_Obj **contentPtr)
{
    TclType *tp = NULL;
    Tcl_Obj *content = NULL;
    int v = -1;

    if (TclAnnotInfo(e, &content, &tp, &v, NULL) != 1 || tp == NULL
	    || tp->kind != TCLT_SUM) {
	content = e;
	tp = (TclType *) cmdT;
	v = -1;
    }
    if (v < 0 && TclTypeValidate(NULL, tp, content, -1, &v) != TCL_OK) {
	return 0;
    }
    if (v < 0 || v >= tp->nfields) {
	return 0;
    }
    *kindPtr = Tcl_GetString(tp->fields[v].name);
    *contentPtr = ScriptBare(content);
    return 1;
}

/*
 * 14 décembre : une valeur s'évalue-t-elle par son texte ? 1 une
 * expression (une commande /e comprise), 0 un script ou une commande en
 * texte, -1 non (une commande /l, ou un script qui en contient une : ses
 * mots gardent leurs têtes, commande par commande).
 */
static int
SourceEligible(Tcl_Obj *objPtr)
{
    TclType *tp = NULL;
    Tcl_Obj **ev;
    Tcl_Size n, i;

    if (TclTypedIsExpr(objPtr)) {
	return 1;
    }
    if (TclTypedIsCommand(objPtr)) {
	switch (TclTypedCommandKind(objPtr)) {
	case 'e':
	    return 1;
	case 'l':
	    return -1;
	default:
	    return 0;
	}
    }
    if (TclAnnotInfo(objPtr, NULL, &tp, NULL, NULL) != 1 || tp == NULL
	    || tp->elem == NULL || Tcl_ListObjGetElements(NULL,
	    ScriptBare(objPtr), &n, &ev) != TCL_OK) {
	return -1;
    }
    for (i = 0; i < n; i++) {
	const char *kind;
	Tcl_Obj *c;

	if (!ScriptCommand(tp->elem, ev[i], &kind, &c)
		|| (kind[0] == 'l' && kind[1] == '\0')) {
	    return -1;
	}
    }
    return 0;
}

static int
SourceExprCallback(void *data[], Tcl_Interp *interp, int result)
{
    Tcl_Obj *r = (Tcl_Obj *) data[0], *src = (Tcl_Obj *) data[1];

    if (result == TCL_OK) {
	Tcl_SetObjResult(interp, r);
    }
    Tcl_DecrRefCount(r);
    Tcl_DecrRefCount(src);
    return result;
}

/*
 * Évaluer une source : un script par TclNREvalObjEx, avec la position que
 * la TIP 280 connaît pour cet objet (le littéral de l'appelant, tant que
 * son appel dure) ; une expression par Tcl_NRExprObj. Sans niveau de pile
 * C : yield passe.
 */
int
TclTypedEvalSource(Tcl_Interp *interp, Tcl_Obj *src, int flags, int isExpr,
	const void *invoker, int word)
{
    if (isExpr) {
	Tcl_Obj *r;

	if (flags & TCL_EVAL_GLOBAL) {
	    Interp *iPtr = (Interp *) interp;
	    CallFrame *saved = iPtr->varFramePtr;
	    int code;

	    Tcl_IncrRefCount(src);
	    iPtr->varFramePtr = iPtr->rootFramePtr;
	    code = Tcl_ExprObj(interp, src, &r);
	    iPtr->varFramePtr = saved;
	    Tcl_DecrRefCount(src);
	    if (code == TCL_OK) {
		Tcl_SetObjResult(interp, r);
		Tcl_DecrRefCount(r);
	    }
	    return code;
	}
	TclNewObj(r);
	Tcl_IncrRefCount(r);
	Tcl_IncrRefCount(src);
	TclNRAddCallback(interp, SourceExprCallback, r, src, NULL, NULL);
	return Tcl_NRExprObj(interp, src, r);
    } else {
	/* la position : celle que l'appelant (uplevel, eval) a cherchée pour
	 * la valeur, donc pour sa source (TclArgumentGet), comme en Tcl
	 * habituel ; aucune recherche de plus */
	return TclNREvalObjEx(interp, src, flags, (const CmdFrame *) invoker,
		word);
    }
}

/*
 * 14 décembre : le relais de TclNREvalObjEx, sans source gardée valide
 * (TclTypedEvalObj, en ligne dans tclTypes.h, a déjà essayé le nœud) : 1 si
 * la valeur est une valeur typée évaluable, son code dans *codePtr ; 0
 * sinon, le cœur l'évalue comme d'habitude.
 */
int
TclTypedEvalSlow(Tcl_Interp *interp, Tcl_Obj *objPtr, int flags,
	const void *invoker, int word, int *codePtr)
{
    TclType *tp = NULL;
    const TclType *root;

    (void) invoker;
    (void) word;
    if (TclAnnotInfo(objPtr, NULL, &tp, NULL, NULL) != 1 || tp == NULL) {
	return 0;
    }
    root = TclTypeSumRoot(tp);
    if (tp->reserved != TCLT_RESERVED_SCRIPT && (root == NULL
	    || root->kind != TCLT_SUM || (root->reserved != TCLT_RESERVED_EXPR
	    && !(root->reserved == 1 && (strcmp(root->name, "command") == 0
	    || strcmp(root->name, "::command") == 0))))) {
	return 0;
    }
    *codePtr = TclTypedEvalScript(interp, objPtr, flags);
    return 1;
}

/*
 * 14 décembre : un script évalué commande par commande, en NR. L'état vit
 * le temps de l'évaluation ; chaque étape pose le rappel de la suivante
 * puis rend la commande au moteur (TclNREvalObjv pour /l, ses mots gardant
 * leurs têtes ; TclNREvalObjEx sur la source d'une commande en texte ;
 * Tcl_NRExprObj pour /e).
 */
typedef struct {
    Tcl_Obj *obj;		/* la valeur évaluée (le type y vit) */
    Tcl_Obj *lst;		/* ses commandes */
    const TclType *cmdT;	/* le type d'une commande */
    Tcl_Size i, n;		/* la commande courante, leur nombre */
    int flags;			/* TCL_EVAL_GLOBAL ou 0 */
} ScriptRun;

static int ScriptStep(Tcl_Interp *interp, ScriptRun *run);

static void
ScriptRunFree(ScriptRun *run)
{
    Tcl_DecrRefCount(run->lst);
    Tcl_DecrRefCount(run->obj);
    Tcl_Free(run);
}

/* data : l'état, l'objet tenu pendant la commande, le résultat d'une
 * expression, le nom de la variante */
static int
ScriptNext(void *data[], Tcl_Interp *interp, int result)
{
    ScriptRun *run = (ScriptRun *) data[0];
    Tcl_Obj *hold = (Tcl_Obj *) data[1], *r = (Tcl_Obj *) data[2];
    const char *kind = (const char *) data[3];

    if (r != NULL) {
	if (result == TCL_OK) {
	    Tcl_SetObjResult(interp, r);
	}
	Tcl_DecrRefCount(r);
    }
    if (hold != NULL) {
	Tcl_DecrRefCount(hold);
    }
    if (result != TCL_OK) {
	if (result == TCL_ERROR) {
	    Tcl_AppendObjToErrorInfo(interp, Tcl_ObjPrintf(
		    "\n    (structured script, command %" TCL_SIZE_MODIFIER
		    "d, /%s)", run->i + 1, kind));
	}
	ScriptRunFree(run);
	return result;
    }
    if (++run->i >= run->n) {
	ScriptRunFree(run);
	return TCL_OK;
    }
    return ScriptStep(interp, run);
}

static int
ScriptStep(Tcl_Interp *interp, ScriptRun *run)
{
    Tcl_Obj *e, *c, *hold;
    const char *kind;

    Tcl_ListObjIndex(NULL, run->lst, run->i, &e);
    if (e == NULL || !ScriptCommand(run->cmdT, e, &kind, &c)) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("script: command %"
		TCL_SIZE_MODIFIER "d is not a command (%s)", run->i + 1,
		e ? Tcl_GetString(e) : ""));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "SCRIPT", (char *) NULL);
	ScriptRunFree(run);
	return TCL_ERROR;
    }
    if (kind[0] == 'l' && kind[1] == '\0') {
	/* les mots, têtes comprises : une copie privée, tenue jusqu'au
	 * rappel (le moteur lit son tableau) */
	Tcl_Size wc;
	Tcl_Obj **wv;

	hold = TclListObjCopy(NULL, c);
	if (hold == NULL) {
	    hold = c;
	    Tcl_IncrRefCount(hold);
	    TclNRAddCallback(interp, ScriptNext, run, hold, NULL,
		    (void *) kind);
	    return TclNREvalObjEx(interp, c, run->flags, NULL, 0);
	}
	Tcl_IncrRefCount(hold);
	Tcl_ListObjGetElements(NULL, hold, &wc, &wv);
	TclNRAddCallback(interp, ScriptNext, run, hold, NULL, (void *) kind);
	if (wc == 0) {
	    return TCL_OK;
	}
	return TclNREvalObjv(interp, wc, wv, run->flags, NULL);
    }
    if (strcmp(kind, "words") == 0 || (kind[0] == 'e' && kind[1] == '\0')) {
	/* une commande en texte : sa source (le nœud) quand elle est une
	 * valeur typée ; sinon le texte, refait */
	int isE = (kind[0] == 'e');

	if (e->typePtr == &tclTypedObjType) {
	    hold = TclTypedSourceOf(e, isE);
	} else {
	    hold = isE ? TclExprTreeText(c) : TclWordsText(c);
	}
	Tcl_IncrRefCount(hold);
	if (isE && !(run->flags & TCL_EVAL_GLOBAL)) {
	    Tcl_Obj *r;

	    TclNewObj(r);
	    Tcl_IncrRefCount(r);
	    TclNRAddCallback(interp, ScriptNext, run, hold, r, (void *) kind);
	    return Tcl_NRExprObj(interp, hold, r);
	}
	if (isE) {
	    /* une expression au niveau global : la commande expr, sur la
	     * source (son bytecode gardé), évaluée comme un mot */
	    Tcl_Obj *w[2], **wv;
	    Tcl_Size wc;

	    w[0] = Tcl_NewStringObj("::expr", -1);
	    w[1] = hold;
	    c = Tcl_NewListObj(2, w);
	    Tcl_DecrRefCount(hold);
	    hold = c;
	    Tcl_IncrRefCount(hold);
	    Tcl_ListObjGetElements(NULL, hold, &wc, &wv);
	    TclNRAddCallback(interp, ScriptNext, run, hold, NULL,
		    (void *) kind);
	    return TclNREvalObjv(interp, wc, wv, run->flags, NULL);
	}
	TclNRAddCallback(interp, ScriptNext, run, hold, NULL, (void *) kind);
	return TclNREvalObjEx(interp, hold, run->flags, NULL, 0);
    }
    Tcl_IncrRefCount(c);
    TclNRAddCallback(interp, ScriptNext, run, c, NULL, (void *) kind);
    return TclNREvalObjEx(interp, c, run->flags, NULL, 0);
}

int
TclTypedEvalScript(Tcl_Interp *interp, Tcl_Obj *objPtr, int flags)
{
    TclType *tp = NULL;
    Tcl_Obj *lst;
    Tcl_Size n;
    ScriptRun *run;
    const TclType *cmdT;

    {
	/* 14 décembre : une valeur évaluable par son texte (une expression,
	 * une commande en texte, un script sans commande /l) s'évalue par sa
	 * source gardée : un appel terminal, comme le Tcl habituel */
	Tcl_Obj *src = TclTypedPeekSource(objPtr);
	int isExpr;

	if (src == NULL) {
	    isExpr = SourceEligible(objPtr);
	    if (isExpr >= 0) {
		src = TclTypedSourceOf(objPtr, isExpr);
	    }
	} else {
	    isExpr = TclIsSourcedNode(TCL_ANNOT_SLOT(objPtr))
		    && TCL_ANNOT_SLOT(objPtr)->typePtr == &tclSourcedObjTypes[1];
	}
	if (src != NULL) {
	    /* la première fois : la source vient d'être posée, l'appelant n'a
	     * pas pu la trouver ; la chercher ici, une fois */
	    CmdFrame *cf = NULL;
	    int word = 0;

	    TclArgumentGet(interp, src, &cf, &word);
	    return TclTypedEvalSource(interp, src, flags, isExpr, cf, word);
	}
    }
    if (TclTypedIsCommand(objPtr)) {
	/* une commande seule : un script d'une commande */
	if (TclAnnotInfo(objPtr, NULL, &tp, NULL, NULL) != 1) {
	    return TCL_ERROR;
	}
	cmdT = TclTypeSumRoot(tp);
	lst = Tcl_NewListObj(1, &objPtr);
    } else {
	if (TclAnnotInfo(objPtr, NULL, &tp, NULL, NULL) != 1 || tp == NULL
		|| tp->elem == NULL) {
	    return TCL_ERROR;
	}
	cmdT = tp->elem;
	lst = ScriptBare(objPtr);
    }
    Tcl_IncrRefCount(lst);
    if (TclListObjLength(interp, lst, &n) != TCL_OK) {
	Tcl_DecrRefCount(lst);
	return TCL_ERROR;
    }
    Tcl_ResetResult(interp);
    if (n == 0) {
	Tcl_DecrRefCount(lst);
	return TCL_OK;
    }
    /*
     * 14 décembre : commande par commande, sans pile C (NR) : chaque
     * commande est rendue au moteur avec le rappel de la suivante ; un
     * yield passe entre deux commandes comme au milieu d'une.
     */
    run = (ScriptRun *) Tcl_Alloc(sizeof(ScriptRun));
    run->obj = objPtr;
    Tcl_IncrRefCount(objPtr);
    run->lst = lst;
    run->cmdT = cmdT;
    run->i = 0;
    run->n = n;
    run->flags = flags & TCL_EVAL_GLOBAL;
    return ScriptStep(interp, run);
}

/* Un mot d'une commande /l, en texte source : un mot annoté garde son
 * annotation ({int}b), puisqu'elle fait partie de la syntaxe. */
static void
ScriptWordText(Tcl_Obj *w, Tcl_DString *ds)
{
    TclAnnotView vw_[1], *vw;
    Tcl_Obj *one, *bare;
    const char *s;
    Tcl_Size l;

    if (TCL_WORD_P(w)) {
	/* 13 décembre : un mot qui porte une tête ({~}^b, {&}exec) : la tête
	 * fait partie de la syntaxe de l'appel */
	Tcl_DStringAppend(ds, "{", 1);
	Tcl_DStringAppend(ds, Tcl_GetString(TCL_WORD_HEAD(w)),
		TCL_AUTO_LENGTH);
	Tcl_DStringAppend(ds, "}", 1);
	w = TCL_WORD_CONTENT(w);
    }
    vw = TclAnnotGetView(w, vw_);

    if (vw != NULL && (vw->t != NULL || vw->n != NULL)) {
	Tcl_Obj *notes = TclAnnotNotesText(w);
	Tcl_Size nl;

	Tcl_IncrRefCount(notes);
	(void) Tcl_GetStringFromObj(notes, &nl);
	Tcl_DStringAppend(ds, "{", 1);
	if (vw->t != NULL) {
	    if (nl > 0) {
		Tcl_DStringAppend(ds, "{", 1);
	    }
	    if (TclAnnotIsTypeRef(vw->t)) {
		Tcl_DStringAppend(ds, TYPEREF_TP(vw->t)->name, TCL_AUTO_LENGTH);
	    } else {
		Tcl_DStringAppend(ds, Tcl_GetString(vw->t), TCL_AUTO_LENGTH);
	    }
	    if (nl > 0) {
		Tcl_DStringAppend(ds, "}", 1);
	    }
	}
	if (nl > 0) {
	    Tcl_DStringAppend(ds, "(", 1);	/* 13 décembre : {{T}(n)} */
	    Tcl_DStringAppend(ds, Tcl_GetString(notes), nl);
	    Tcl_DStringAppend(ds, ")", 1);
	}
	Tcl_DStringAppend(ds, "}", 1);
	Tcl_DecrRefCount(notes);
	bare = ScriptBare(w);
    } else {
	bare = w;
    }
    one = Tcl_NewListObj(1, &bare);	/* citée comme un élément */
    Tcl_IncrRefCount(one);
    s = Tcl_GetStringFromObj(one, &l);
    Tcl_DStringAppend(ds, s, l);
    Tcl_DecrRefCount(one);
}

/* 13 décembre : la variante d'une commande typée ('l', 's', 'e'), 0 sinon */
int
TclTypedCommandKind(Tcl_Obj *objPtr)
{
    TclType *tp = NULL;
    const char *kind;
    Tcl_Obj *c;

    if (!TclTypedIsCommand(objPtr)
	    || TclAnnotInfo(objPtr, NULL, &tp, NULL, NULL) != 1
	    || !ScriptCommand(TclTypeSumRoot(tp), objPtr, &kind, &c)
	    || kind[0] == '\0') {
	return 0;
    }
    if (strcmp(kind, "words") == 0) {
	return 'w';
    }
    return (kind[1] == '\0') ? kind[0] : 0;
}

/* 13 décembre : le texte d'une commande /l seule (call), ses têtes
 * comprises ; NULL pour une autre variante (sa chaîne reste son contenu). */
Tcl_Obj *
TclTypedCommandText(Tcl_Obj *objPtr)
{
    TclType *tp = NULL;
    const char *kind;
    Tcl_Obj *c, **wv, *res;
    Tcl_Size wc, k;
    Tcl_DString ds;

    if (!TclTypedIsCommand(objPtr)
	    || TclAnnotInfo(objPtr, NULL, &tp, NULL, NULL) != 1
	    || !ScriptCommand(TclTypeSumRoot(tp), objPtr, &kind, &c)) {
	return NULL;
    }
    if (kind[0] == 'e' && kind[1] == '\0') {
	return TclExprTreeText(c);	/* 13 décembre : le texte de l'arbre */
    }
    if (strcmp(kind, "words") == 0) {
	return TclWordsText(c);		/* les mots source joints */
    }
    if (kind[0] != 'l' || kind[1] != '\0'
	    || Tcl_ListObjGetElements(NULL, c, &wc, &wv) != TCL_OK) {
	return NULL;
    }
    Tcl_DStringInit(&ds);
    for (k = 0; k < wc; k++) {
	if (k > 0) {
	    Tcl_DStringAppend(&ds, " ", 1);
	}
	ScriptWordText(wv[k], &ds);
    }
    res = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
    return res;
}

Tcl_Obj *
TclTypedScriptText(Tcl_Obj *objPtr)
{
    TclType *tp = NULL;
    Tcl_Obj *lst, **ev, *res;
    Tcl_Size n, i;
    Tcl_DString ds;

    if (TclAnnotInfo(objPtr, NULL, &tp, NULL, NULL) != 1 || tp == NULL
	    || tp->elem == NULL) {
	return NULL;
    }
    lst = ScriptBare(objPtr);
    if (Tcl_ListObjGetElements(NULL, lst, &n, &ev) != TCL_OK) {
	return NULL;
    }
    Tcl_DStringInit(&ds);
    for (i = 0; i < n; i++) {
	const char *kind;
	Tcl_Obj *c;

	if (i > 0) {
	    Tcl_DStringAppend(&ds, "\n", 1);
	}
	if (!ScriptCommand(tp->elem, ev[i], &kind, &c)) {
	    Tcl_DStringAppend(&ds, Tcl_GetString(ev[i]), TCL_AUTO_LENGTH);
	} else if (kind[0] == 'l' && kind[1] == '\0') {
	    Tcl_Size wc, k;
	    Tcl_Obj **wv;

	    if (Tcl_ListObjGetElements(NULL, c, &wc, &wv) != TCL_OK) {
		Tcl_DStringAppend(&ds, Tcl_GetString(c), TCL_AUTO_LENGTH);
		continue;
	    }
	    for (k = 0; k < wc; k++) {
		if (k > 0) {
		    Tcl_DStringAppend(&ds, " ", 1);
		}
		ScriptWordText(wv[k], &ds);
	    }
	} else if (strcmp(kind, "words") == 0) {
	    Tcl_Obj *src = TclWordsText(c);

	    Tcl_IncrRefCount(src);
	    Tcl_DStringAppend(&ds, Tcl_GetString(src), TCL_AUTO_LENGTH);
	    Tcl_DecrRefCount(src);
	} else if (kind[0] == 'e' && kind[1] == '\0') {
	    Tcl_Obj *src = TclExprTreeText(c);

	    Tcl_IncrRefCount(src);
	    Tcl_DStringAppend(&ds, "expr {", 6);
	    Tcl_DStringAppend(&ds, Tcl_GetString(src), TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "}", 1);
	    Tcl_DecrRefCount(src);
	} else {
	    Tcl_DStringAppend(&ds, Tcl_GetString(c), TCL_AUTO_LENGTH);
	}
    }
    res = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
    return res;
}

/*
 * 13 décembre : le type réservé verb, un préfixe de commande (un rappel) :
 * le verbe et ses premiers arguments, que le receveur complète. L'espèce du
 * verbe est constatée à l'entrée et devient la variante (info cmdtype :
 * proc, native, alias, ensemble, coroutine, object, import ; lambda pour
 * apply {args corps ?ns?}) ; le nom est qualifié dans l'espace de noms de
 * celui qui l'écrit, une lambda reçoit le sien. Un verbe introuvable est une
 * erreur, sauf un nom déjà pleinement qualifié (une procédure définie plus
 * loin) : variante unresolved, vérifiée à l'appel.
 */
static const char *const verbSpecies[] = {
    "proc", "native", "alias", "ensemble", "coroutine", "object", "import",
    "lambda", "unresolved", NULL
};

int
TclTypeIsVerb(const TclType *tp)
{
    const TclType *root = (tp != NULL) ? TclTypeSumRoot(tp) : NULL;

    return root != NULL && (root->reserved == TCLT_RESERVED_VERB
	    || (root->family != NULL && root->family->name != NULL
	    && (strcmp(root->family->name, "::verb") == 0
	    || strcmp(root->family->name, "verb") == 0)));
}

/* le préfixe content (privé) qualifié sur place ; *speciesPtr : l'indice
 * de la variante */
int
TclVerbNormalize(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *content,
	int *speciesPtr)
{
    const TclType *root = TclTypeSumRoot(tp);
    Tcl_Obj **v, *first, *full = NULL, *c = content;
    Tcl_Size n;
    Tcl_Command cmd;
    const char *sp = "native", *name;
    int k, want = (tp->variantOf != NULL) ? (int) tp->variantIdx
	    : *speciesPtr;
    Tcl_Namespace *ns;

    if (interp == NULL) {
	return TCL_ERROR;		/* une commande ne se cherche qu'avec lui */
    }
    if (TclIsAnnotated(content) || Tcl_IsShared(content)) {
	return TCL_ERROR;
    }
    if (Tcl_ListObjGetElements(interp, c, &n, &v) != TCL_OK) {
	return TCL_ERROR;
    }
    if (n >= 4 && strcmp(Tcl_GetString(v[0]), "::tcl::verb::call") == 0) {
	/* déjà sous contrat : le préfixe intérieur (et ce qui a été ajouté
	 * après), relu, puis remis sous le contrat de ce type */
	Tcl_Obj *in = Tcl_DuplicateObj(v[3]);
	Tcl_Size il = 0;

	Tcl_ListObjLength(NULL, in, &il);
	Tcl_ListObjReplace(NULL, in, il, 0, n - 4, v + 4);
	Tcl_IncrRefCount(in);
	Tcl_ListObjGetElements(NULL, in, &n, &v);
	Tcl_SetListObj(c, n, v);
	Tcl_DecrRefCount(in);
	if (Tcl_ListObjGetElements(interp, c, &n, &v) != TCL_OK) {
	    return TCL_ERROR;
	}
    }
    if (n == 0) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"a verb needs a command: the prefix is empty", -1));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", (char *) NULL);
	return TCL_ERROR;
    }
    first = v[0];
    name = Tcl_GetString(first);
    ns = VerbNamespace(interp);
    cmd = Tcl_FindCommand(interp, name, ns, 0);
    if (cmd == NULL) {
	if (name[0] == ':' && name[1] == ':') {
	    sp = "unresolved";		/* plus loin : vérifié à l'appel */
	} else {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "verb \"%s\" is not a command (in %s)", name,
		    ns->fullName));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "UNKNOWN",
		    (char *) NULL);
	    return TCL_ERROR;
	}
    } else {
	full = Tcl_NewObj();
	Tcl_IncrRefCount(full);
	Tcl_GetCommandFullName(interp, cmd, full);
	sp = TclGetCommandTypeName(cmd);
	if (strcmp(Tcl_GetString(full), "::apply") == 0) {
	    /* apply {args corps ?ns?} : une lambda, son espace de noms */
	    Tcl_Obj **lv;
	    Tcl_Size ln;

	    if (n < 2 || Tcl_ListObjGetElements(NULL, v[1], &ln, &lv) != TCL_OK
		    || ln < 2 || ln > 3) {
		Tcl_DecrRefCount(full);
		Tcl_SetObjResult(interp, Tcl_NewStringObj(
			"a lambda is apply {args body ?namespace?}", -1));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "LAMBDA",
			(char *) NULL);
		return TCL_ERROR;
	    }
	    sp = "lambda";
	    if (ln == 2) {
		Tcl_Obj *lam = Tcl_DuplicateObj(v[1]);

		Tcl_ListObjAppendElement(NULL, lam, Tcl_NewStringObj(
			ns->fullName, -1));
		Tcl_ListObjReplace(NULL, c, 1, 1, 1, &lam);
	    }
	}
	Tcl_ListObjReplace(NULL, c, 0, 1, 1, &full);
	Tcl_DecrRefCount(full);
    }
    for (k = 0; verbSpecies[k] != NULL; k++) {
	if (strcmp(sp, verbSpecies[k]) == 0) {
	    break;
	}
    }
    if (verbSpecies[k] == NULL) {
	k = 1;				/* une espèce d'extension : native */
    }
    k = (int) TclTypeFieldIndex(root, verbSpecies[k]);
    if (want >= 0 && k != want) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"verb \"%s\" is a %s, not a %s", name,
		Tcl_GetString(root->fields[k].name),
		Tcl_GetString(root->fields[want].name)));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "SPECIES",
		(char *) NULL);
	return TCL_ERROR;
    }
    {
	int needsCall = 0;

	if (TclVerbCheckSignature(interp, root, c, &needsCall) != TCL_OK) {
	    return TCL_ERROR;		/* étape 2 : la signature */
	}
	if (needsCall) {
	    /* étape 3 : le contrat à l'appel, dans le préfixe */
	    Tcl_Obj *w[4], *sig = NULL, *ret = NULL;

	    Tcl_ListObjIndex(NULL, root->familyArgs, 0, &sig);
	    Tcl_ListObjIndex(NULL, root->familyArgs, 1, &ret);
	    w[0] = Tcl_NewStringObj("::tcl::verb::call", -1);
	    w[1] = sig;
	    w[2] = ret;
	    w[3] = Tcl_DuplicateObj(c);
	    Tcl_SetListObj(c, 4, w);
	}
    }
    *speciesPtr = k;
    return TCL_OK;
}

/*
 * 13 décembre, étapes 2 et 3 : la signature attendue d'un verbe,
 * verb(signature, retour), comparée à sa cible à l'entrée, et le contrat à
 * l'appel. Une suite de paramètres positionnels, comme les lit une
 * procédure typée : des paramètres fixes avant (avec défauts), un groupe
 * variadique ({T}args... n'importe où, {list.T}args en fin, args), des
 * paramètres fixes après (TIP 288). Un paramètre est une valeur d'un type
 * (ou non typée) ou un lien {var.T} (un nom de variable).
 */
typedef struct {
    const TclType *tp;		/* le type de la valeur, ou de la variable
				 * liée ; NULL : non typé */
    int isVar;			/* {var.T} : un nom de variable */
    const char *name;
    int opt;			/* un défaut : le mot peut manquer */
} VPar;

typedef struct {
    Tcl_Size nb;		/* fixes avant (ou tous, sans variadique) */
    VPar *before;
    int hasVar;			/* un groupe variadique */
    Tcl_Size group;		/* mots par répétition */
    int vmin;			/* répétitions au moins */
    VPar *grp;
    Tcl_Size na;		/* fixes après */
    VPar *after;
} VerbParams;

#define VP_INF ((Tcl_Size) -1)

static void
VPFree(VerbParams *vp)
{
    Tcl_Free(vp->before);
    Tcl_Free(vp->grp);
    Tcl_Free(vp->after);
    memset(vp, 0, sizeof(*vp));
}

static VPar *
VPArr(Tcl_Size n)
{
    VPar *a = (VPar *) Tcl_Alloc(sizeof(VPar) * (n + 1));

    memset(a, 0, sizeof(VPar) * (n + 1));
    return a;
}

/* le paramètre d'un champ de type t ({var.T} : un lien) */
static void
VPSet(VPar *p, const TclType *t, const char *name, int opt)
{
    p->name = name;
    p->opt = opt;
    p->isVar = 0;
    p->tp = t;
    if (t != NULL && t->name != NULL && strncmp(t->name, "var", 3) == 0
	    && (t->name[3] == '\0' || t->name[3] == '<'
	    || t->name[3] == '.')) {
	p->isVar = 1;
	p->tp = (t->kind == TCLT_LIST || t->elem != NULL) ? t->elem : NULL;
    }
}

/* le groupe variadique d'élément t (un produit : un mot par champ) */
static void
VPGroup(VerbParams *vp, const TclType *t, const char *name, int vmin)
{
    Tcl_Size k;

    vp->hasVar = 1;
    vp->vmin = vmin;
    if (t != NULL && t->kind == TCLT_PRODUCT && t->nfields > 0) {
	vp->group = t->nfields;
	vp->grp = VPArr(t->nfields);
	for (k = 0; k < t->nfields; k++) {
	    VPSet(&vp->grp[k], t->fields[k].type,
		    Tcl_GetString(t->fields[k].name), 0);
	}
    } else {
	vp->group = 1;
	vp->grp = VPArr(1);
	VPSet(&vp->grp[0], t, name, 0);
    }
}

static Tcl_Size
VPMin(const VerbParams *vp)
{
    Tcl_Size k, r = vp->na;

    for (k = 0; k < vp->nb; k++) {
	if (!vp->before[k].opt) {
	    r++;
	}
    }
    return r + (vp->hasVar ? vp->vmin * vp->group : 0);
}

static Tcl_Size
VPMax(const VerbParams *vp)
{
    return vp->hasVar ? VP_INF : vp->nb + vp->na;
}

/*
 * Les paramètres des N mots (TIP 288) : out[0..N-1]. Les défauts d'avant
 * prennent un mot tant qu'il en reste assez pour la suite ; les fixes
 * d'après se prennent depuis la fin ; le milieu va au groupe. 0 si N mots
 * ne conviennent pas.
 */
static int
VPAssign(const VerbParams *vp, Tcl_Size N, const VPar **out)
{
    Tcl_Size k, j = 0, req = 0, optN = 0, extra, V;

    for (k = 0; k < vp->nb; k++) {
	if (vp->before[k].opt) {
	    optN++;
	} else {
	    req++;
	}
    }
    extra = N - req - vp->na - (vp->hasVar ? vp->vmin * vp->group : 0);
    if (extra < 0) {
	return 0;
    }
    if (!vp->hasVar && extra > optN) {
	return 0;
    }
    for (k = 0; k < vp->nb; k++) {
	if (vp->before[k].opt) {
	    if (extra > 0) {
		extra--;
		out[j++] = &vp->before[k];
	    }
	} else {
	    out[j++] = &vp->before[k];
	}
    }
    V = N - j - vp->na;
    if (vp->hasVar) {
	if (V < vp->vmin * vp->group || V % vp->group != 0) {
	    return 0;
	}
	for (k = 0; k < V; k++) {
	    out[j++] = &vp->grp[k % vp->group];
	}
    } else if (V != 0) {
	return 0;
    }
    for (k = 0; k < vp->na; k++) {
	out[j++] = &vp->after[k];
    }
    return 1;
}

/* une liste d'arguments de proc ({a {b 0} args}) ou un produit
 * ({{string}a; {int}b ?= 0; {var.int}n; {string}args...}) ; texte vide :
 * rien. Une option (-x) n'a pas de sens : le receveur ne donne que des
 * positionnels. */
static int
VPFromText(Tcl_Interp *interp, Tcl_Obj *text, VerbParams *vp)
{
    Tcl_Obj **v;
    Tcl_Size n, k, len, vat = -1;
    const char *s = Tcl_GetStringFromObj(text, &len);
    int isList = 1;
    TclType *pt;

    memset(vp, 0, sizeof(*vp));
    if (Tcl_ListObjGetElements(NULL, text, &n, &v) == TCL_OK) {
	for (k = 0; k < n && isList; k++) {
	    Tcl_Size m;
	    Tcl_Obj **e;

	    if (Tcl_ListObjGetElements(NULL, v[k], &m, &e) != TCL_OK
		    || m < 1 || m > 2 || strpbrk(Tcl_GetString(e[0]),
		    "{}; ") != NULL) {
		isList = 0;
	    }
	}
	if (n == 1 && strchr(s, '{') != NULL && strchr(s, '}') != NULL
		&& strchr(Tcl_GetString(v[0]), ' ') != NULL) {
	    /* {{string}a; {string}b} écrit avec ses accolades : son texte */
	    return VPFromText(interp, v[0], vp);
	}
    } else {
	isList = 0;
    }
    if (isList) {
	Tcl_Size nf = n;

	if (n > 0) {
	    Tcl_Obj *last;

	    Tcl_ListObjIndex(NULL, v[n - 1], 0, &last);
	    if (strcmp(Tcl_GetString(last), "args") == 0) {
		nf = n - 1;
		VPGroup(vp, NULL, "args", 0);
	    }
	}
	vp->nb = nf;
	vp->before = VPArr(nf);
	vp->after = VPArr(0);
	for (k = 0; k < nf; k++) {
	    Tcl_Size m;
	    Tcl_Obj **e;

	    Tcl_ListObjGetElements(NULL, v[k], &m, &e);
	    VPSet(&vp->before[k], NULL, Tcl_GetString(e[0]), m == 2);
	}
	return TCL_OK;
    }
    pt = TclTypeParse(interp, s, len);
    if (pt == NULL) {
	return TCL_ERROR;
    }
    if (pt->kind != TCLT_PRODUCT) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("a verb signature is a list "
		"of arguments or a product of typed fields, not \"%s\"", s));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "SIGNATURE",
		(char *) NULL);
	return TCL_ERROR;
    }
    for (k = 0; k < pt->nfields; k++) {
	const char *fn = Tcl_GetString(pt->fields[k].name);
	size_t fl = strlen(fn);

	if (fn[0] == '-') {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("a verb signature gives "
		    "positional arguments: option \"%s\" makes no sense", fn));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "SIGNATURE",
		    (char *) NULL);
	    return TCL_ERROR;
	}
	if ((fl > 3 && strcmp(fn + fl - 3, "...") == 0)
		|| (k == pt->nfields - 1 && strcmp(fn, "args") == 0)) {
	    if (vat >= 0) {
		Tcl_SetObjResult(interp, Tcl_NewStringObj("a verb signature "
			"has at most one variable field", -1));
		return TCL_ERROR;
	    }
	    vat = k;
	}
    }
    vp->nb = (vat >= 0) ? vat : pt->nfields;
    vp->na = (vat >= 0) ? pt->nfields - vat - 1 : 0;
    vp->before = VPArr(vp->nb);
    vp->after = VPArr(vp->na);
    for (k = 0; k < vp->nb; k++) {
	VPSet(&vp->before[k], pt->fields[k].type,
		Tcl_GetString(pt->fields[k].name), pt->fields[k].defval != NULL);
    }
    for (k = 0; k < vp->na; k++) {
	VPSet(&vp->after[k], pt->fields[vat + 1 + k].type,
		Tcl_GetString(pt->fields[vat + 1 + k].name), 0);
    }
    if (vat >= 0) {
	const TclType *t = pt->fields[vat].type;
	const char *fn = Tcl_GetString(pt->fields[vat].name);

	if (strcmp(fn, "args") == 0) {	/* {list.T}args : zéro ou plus */
	    VPGroup(vp, (t != NULL && t->kind == TCLT_LIST) ? t->elem : NULL,
		    fn, 0);
	} else {			/* {T}nom... : au moins une, sauf ?= */
	    VPGroup(vp, t, fn, pt->fields[vat].defval == NULL);
	}
    }
    return TCL_OK;
}

/* les paramètres positionnels d'une procédure (typée ou non) ; *retPtr son
 * retour déclaré (NULL : non déclaré, ou rendu déplié) */
static int
VPFromProc(Tcl_Interp *interp, Proc *procPtr, VerbParams *vp,
	const TclType **retPtr)
{
    TclTypedSig *sig = (TclTypedSig *) procPtr->typedSig;
    Tcl_Size k;

    memset(vp, 0, sizeof(*vp));
    *retPtr = NULL;
    if (sig != NULL && sig->retText != NULL && !sig->unfold) {
	*retPtr = TclTypeParse(interp, Tcl_GetString(sig->retText), -1);
	Tcl_ResetResult(interp);
    }
    if (sig != NULL && sig->n >= 0) {
	Tcl_Size npos = sig->npos, vp0 = sig->vpos;

	vp->nb = (vp0 >= 0) ? vp0 : npos;
	vp->na = (vp0 >= 0) ? npos - vp0 - 1 : 0;
	vp->before = VPArr(vp->nb);
	vp->after = VPArr(vp->na);
	for (k = 0; k < npos; k++) {
	    TypedArg *a = &sig->a[sig->pos[k]];
	    const TclType *t = (a->typeText != NULL) ? TclTypeParse(interp,
		    Tcl_GetString(a->typeText), -1) : NULL;
	    int opt = (a->defval != NULL || a->defcmd != NULL
		    || a->allDefault);

	    if (k == vp0) {
		/* {T}nom... : la locale est une liste de T */
		VPGroup(vp, (t != NULL && t->kind == TCLT_LIST) ? t->elem : t,
			Tcl_GetString(a->name), a->vmin);
	    } else if (vp0 >= 0 && k > vp0) {
		VPSet(&vp->after[k - vp0 - 1], t, Tcl_GetString(a->name), 0);
	    } else {
		VPSet(&vp->before[k], t, Tcl_GetString(a->name), opt);
	    }
	    if (a->isVar) {
		VPar *p = (k == vp0) ? NULL : (vp0 >= 0 && k > vp0)
			? &vp->after[k - vp0 - 1] : &vp->before[k];

		if (p != NULL) {
		    p->isVar = 1;
		    p->tp = (a->varElem != NULL) ? TclTypeParse(interp,
			    Tcl_GetString(a->varElem), -1) : NULL;
		}
	    }
	}
	if (sig->rest && vp0 < 0) {
	    TypedArg *a = &sig->a[sig->n - 1];
	    const TclType *lt = (a->typeText != NULL) ? TclTypeParse(interp,
		    Tcl_GetString(a->typeText), -1) : NULL;

	    VPGroup(vp, (lt != NULL && lt->kind == TCLT_LIST) ? lt->elem : NULL,
		    "args", 0);
	}
	Tcl_ResetResult(interp);
	return TCL_OK;
    }
    {
	CompiledLocal *lp = procPtr->firstLocalPtr;
	Tcl_Size nf = procPtr->numArgs;
	int rest = 0;

	for (k = 0, lp = procPtr->firstLocalPtr; k < procPtr->numArgs
		&& lp != NULL; k++, lp = lp->nextPtr) {
	    if (lp->flags & VAR_IS_ARGS) {
		rest = 1;
	    }
	}
	if (rest) {
	    nf--;
	    VPGroup(vp, NULL, "args", 0);
	}
	vp->nb = nf;
	vp->before = VPArr(nf);
	vp->after = VPArr(0);
	for (k = 0, lp = procPtr->firstLocalPtr; k < nf && lp != NULL;
		k++, lp = lp->nextPtr) {
	    VPSet(&vp->before[k], NULL, lp->name, lp->defValuePtr != NULL);
	}
    }
    return TCL_OK;
}

static const char *
VPTypeName(const VPar *p, char *buf, size_t sz)
{
    if (p == NULL) {
	return "?";
    }
    if (p->isVar) {
	if (p->tp == NULL) {
	    return "a variable name";
	}
	snprintf(buf, sz, "a variable name, var.%s", p->tp->name);
	return buf;
    }
    return (p->tp != NULL) ? p->tp->name : "untyped";
}

/* une valeur du type got entre-t-elle dans le paramètre de type want ? */
static int
VPEnters(Tcl_Interp *interp, const TclType *want, const TclType *got)
{
    if (want == NULL || got == NULL || TclTypeIsPlainString(want)
	    || TclTypeIsAny(want) || TclTypeEnters(want, got)) {
	return 1;
    }
    return TclTypeFindRule(TclTypeGetData(interp), got->name, want->name)
	    != NULL;
}

/* le mot e de la signature convient-il au paramètre t de la cible ? Un lien
 * se vérifie par le type de sa variable ; une signature en liste (non
 * typée) ne dit rien d'un lien : accepté */
static int
VPParFits(Tcl_Interp *interp, const VPar *t, const VPar *e, int expTyped,
	const char **whyPtr)
{
    if (t->isVar && !e->isVar) {
	if (!expTyped) {
	    return 1;
	}
	*whyPtr = "takes a variable name, the signature gives a value";
	return 0;
    }
    if (!t->isVar && e->isVar) {
	if (t->tp == NULL || TclTypeIsPlainString(t->tp)
		|| TclTypeIsAny(t->tp)) {
	    return 1;			/* il reçoit le nom */
	}
	*whyPtr = "takes a value, the signature gives a variable name";
	return 0;
    }
    if (!VPEnters(interp, t->tp, e->tp)) {
	*whyPtr = NULL;
	return 0;
    }
    return 1;
}

static Tcl_Obj *
VPRange(Tcl_Size lo, Tcl_Size hi)
{
    if (hi == VP_INF) {
	return Tcl_ObjPrintf("%" TCL_SIZE_MODIFIER "d or more", lo);
    }
    if (lo == hi) {
	return Tcl_ObjPrintf("%" TCL_SIZE_MODIFIER "d", lo);
    }
    return Tcl_ObjPrintf("%" TCL_SIZE_MODIFIER "d to %" TCL_SIZE_MODIFIER
	    "d", lo, hi);
}

static int
VPTyped(const VerbParams *vp)
{
    Tcl_Size k;

    for (k = 0; k < vp->nb; k++) {
	if (vp->before[k].tp != NULL || vp->before[k].isVar) {
	    return 1;
	}
    }
    for (k = 0; k < vp->na; k++) {
	if (vp->after[k].tp != NULL || vp->after[k].isVar) {
	    return 1;
	}
    }
    for (k = 0; k < vp->group; k++) {
	if (vp->grp[k].tp != NULL || vp->grp[k].isVar) {
	    return 1;
	}
    }
    return 0;
}

/*
 * La cible (tgt NULL : inconnue) contre la signature exp, les m premiers
 * mots donnés par le préfixe. Les nombres de mots que la signature peut
 * donner sont essayés (le moins, le plus, une répétition de plus). Rend
 * aussi *needsCallPtr : reste-t-il à vérifier à l'appel ?
 */
static int
VPMatch(Tcl_Interp *interp, const char *who, const VerbParams *tgt,
	Tcl_Size m, const VerbParams *exp, const TclType *tgtRet,
	const TclType *expRet, int *needsCallPtr)
{
    Tcl_Size emin = VPMin(exp), emax = VPMax(exp), tries[8], nt = 0, t, k;
    int expTyped = VPTyped(exp);

    *needsCallPtr = (expRet != NULL && tgtRet == NULL);
    if (tgt == NULL) {
	if (expTyped) {
	    *needsCallPtr = 1;
	}
	return TCL_OK;
    }
    if (emax == VP_INF && VPMax(tgt) != VP_INF) {
	/* la signature peut donner autant d'arguments qu'on veut */
	tries[nt++] = (VPMax(tgt) >= m ? VPMax(tgt) - m : 0) + 1;
	if (tries[0] < emin) {
	    tries[0] = emin;
	}
    }
    tries[nt++] = emin;
    if (emax != VP_INF) {
	for (k = emin + 1; k <= emax && nt < 7; k++) {
	    tries[nt++] = k;
	}
    } else {
	tries[nt++] = emin + exp->group;
    }
    for (t = 0; t < nt; t++) {
	Tcl_Size E = tries[t], N = m + E;
	const VPar **ta = (const VPar **) Tcl_Alloc(sizeof(VPar *) * (N + 1));
	const VPar **ea = (const VPar **) Tcl_Alloc(sizeof(VPar *) * (E + 1));

	if (!VPAssign(exp, E, ea)) {
	    Tcl_Free((void *) ta);
	    Tcl_Free((void *) ea);
	    continue;
	}
	if (!VPAssign(tgt, N, ta)) {
	    Tcl_Size tmin = VPMin(tgt), tmax = VPMax(tgt);
	    Tcl_Obj *a, *b;
	    char by[48] = "";

	    Tcl_Free((void *) ta);
	    Tcl_Free((void *) ea);
	    a = VPRange(tmin > m ? tmin - m : 0,
		    tmax == VP_INF ? VP_INF : (tmax > m ? tmax - m : 0));

	    if (tgt->hasVar && tgt->group > 1) {
		snprintf(by, sizeof(by), " (by %" TCL_SIZE_MODIFIER "d)",
			tgt->group);
	    }
	    b = VPRange(emin, emax);
	    Tcl_IncrRefCount(a);
	    Tcl_IncrRefCount(b);
	    if (tmax != VP_INF && m > tmax) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("verb %s takes at most %"
			TCL_SIZE_MODIFIER "d arguments, its prefix already "
			"gives %" TCL_SIZE_MODIFIER "d", who, tmax, m));
	    } else {
		const char *as = Tcl_GetString(a);

		Tcl_SetObjResult(interp, Tcl_ObjPrintf("verb %s takes %s%s%s%s "
			"after its prefix, the signature gives %s", who,
			strcmp(as, "0") == 0 ? "no more" : as,
			" argument", strcmp(as, "1") == 0
			|| strcmp(as, "0") == 0 ? "" : "s", by, Tcl_GetString(b)));
	    }
	    Tcl_DecrRefCount(a);
	    Tcl_DecrRefCount(b);
	    goto err;
	}
	for (k = 0; k < E; k++) {
	    const char *why = NULL;

	    if (!VPParFits(interp, ta[m + k], ea[k], expTyped, &why)) {
		if (why != NULL) {
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf("verb %s: parameter "
			    "\"%s\" %s (\"%s\")", who, ta[m + k]->name, why,
			    ea[k]->name));
		} else {
		    char b1[200], b2[200];

		    Tcl_SetObjResult(interp, Tcl_ObjPrintf("verb %s: argument %"
			    TCL_SIZE_MODIFIER "d of the signature (%s, %s) "
			    "does not enter parameter \"%s\" (%s)", who, k + 1,
			    ea[k]->name, VPTypeName(ea[k], b1, sizeof(b1)),
			    ta[m + k]->name, VPTypeName(ta[m + k], b2,
			    sizeof(b2))));
		}
		Tcl_Free((void *) ta);
		Tcl_Free((void *) ea);
		goto err;
	    }
	    if (ea[k]->tp != NULL && !ea[k]->isVar && ta[m + k]->tp == NULL) {
		*needsCallPtr = 1;	/* la cible ne type pas : à l'appel */
	    }
	}
	Tcl_Free((void *) ta);
	Tcl_Free((void *) ea);
    }
    if (expRet != NULL && tgtRet != NULL && !VPEnters(interp, expRet,
	    tgtRet)) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("verb %s returns %s, the "
		"signature expects %s", who, tgtRet->name, expRet->name));
	goto err;
    }
    return TCL_OK;
  err:
    Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "SIGNATURE",
	    (char *) NULL);
    return TCL_ERROR;
}

/*
 * Les options d'une procédure typée en tête du préfixe v[1..n-1] : rend
 * l'indice du premier mot positionnel (n s'il n'y en a pas), *ddPtr : un
 * « -- » les termine déjà.
 */
static Tcl_Size
ProcOptWalk(TclTypedSig *sig, Tcl_Obj *const *v, Tcl_Size n, int *ddPtr)
{
    Tcl_Size i = 1, o;

    *ddPtr = 0;
    while (i < n) {
	const char *w = Tcl_GetString(v[i]);
	size_t wl = strlen(w);
	Tcl_Size hit = -1, nhit = 0;

	if (strcmp(w, "--") == 0) {
	    *ddPtr = 1;
	    return i + 1;
	}
	if (w[0] != '-' || sig == NULL) {
	    break;
	}
	for (o = 0; o < sig->nopts; o++) {
	    const char *on = Tcl_GetString(sig->opts[o].opt);

	    if (strcmp(on, w) == 0) {
		hit = o;
		nhit = 1;
		break;
	    }
	    if (strncmp(on, w, wl) == 0) {
		hit = o;
		nhit++;
	    }
	}
	if (nhit != 1) {
	    break;
	}
	i += 1 + sig->opts[hit].nvals;
    }
    return (i > n) ? n : i;
}

/*
 * 14 décembre : les mots du préfixe contre les paramètres qu'ils
 * remplissent. words[k] (idx[k] : sa place dans le préfixe, ou -1 pour un
 * mot venu d'un alias ou d'un ensemble). Un mot qui n'entre pas est refusé ;
 * un mot qui entre est rangé typé dans le préfixe (la cible ne le revérifie
 * pas). Un lien, un mot qui porte une tête, un paramètre non typé : rien.
 */
static int
VPCheckPrefix(Tcl_Interp *interp, const char *who, const VerbParams *tgt,
	Tcl_Obj *words, Tcl_Size *idx, Tcl_Obj *prefix)
{
    Tcl_Size m, N, k, lo, hi;
    Tcl_Obj **w;
    const VPar **ta;
    int found = 0;

    Tcl_ListObjGetElements(NULL, words, &m, &w);
    if (m == 0) {
	return TCL_OK;
    }
    lo = VPMin(tgt) > m ? VPMin(tgt) : m;
    hi = lo + (tgt->hasVar ? tgt->group : 0) + 2;
    ta = (const VPar **) Tcl_Alloc(sizeof(VPar *) * (hi + 1));
    for (N = lo; N <= hi && !found; N++) {
	found = VPAssign(tgt, N, ta);
    }
    if (!found) {
	Tcl_Free((void *) ta);
	return TCL_OK;			/* l'arité le dira */
    }
    for (k = 0; k < m; k++) {
	const VPar *p = ta[k];
	Tcl_Obj *c;

	if (p->isVar || p->tp == NULL || TCL_WORD_P(w[k])
		|| TclTypeIsPlainString(p->tp) || TclTypeIsAny(p->tp)) {
	    continue;
	}
	c = TclTypedConform(interp, (TclType *) p->tp, w[k]);
	if (c == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("verb %s: prefix word %"
		    TCL_SIZE_MODIFIER "d (\"%s\") does not fit parameter "
		    "\"%s\": %s", who, k + 1, Tcl_GetString(w[k]), p->name,
		    Tcl_GetString(Tcl_GetObjResult(interp))));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "PREFIX",
		    (char *) NULL);
	    Tcl_Free((void *) ta);
	    return TCL_ERROR;
	}
	if (idx[k] >= 0) {
	    Tcl_Obj *t = TclNewAnnotated(interp, (TclType *) p->tp, -1, c);

	    Tcl_ListObjReplace(NULL, prefix, idx[k], 1, 1, &t);
	} else {
	    TclDiscard(c);
	}
    }
    Tcl_Free((void *) ta);
    return TCL_OK;
}

/*
 * 14 décembre : la sous-commande d'un ensemble, si le préfixe la contient.
 * Rend la commande visée (une référence) et ses mots ajoutés (*mapPtr,
 * une liste, ou NULL), ou NULL avec *errPtr : erreur posée. Un ensemble à
 * paramètres, ou qui a un gestionnaire « unknown », n'est pas vérifié
 * (NULL, sans erreur).
 */
static Tcl_Obj *
EnsembleTarget(Tcl_Interp *interp, Tcl_Command cmd, Tcl_Obj *sub,
	Tcl_Obj **mapPtr, int *errPtr)
{
    Tcl_Obj *map = NULL, *list = NULL, *params = NULL, *unk = NULL, *found
	    = NULL, *target = NULL, **cv, *own = NULL;
    Tcl_Size nc = 0, k, nfound = 0, sl;
    int flags = 0;
    const char *sw = Tcl_GetStringFromObj(sub, &sl);
    Tcl_Namespace *ns = NULL;

    *errPtr = 0;
    *mapPtr = NULL;
    if (Tcl_GetEnsembleParameterList(NULL, cmd, &params) == TCL_OK
	    && params != NULL) {
	Tcl_Size np = 0;

	Tcl_ListObjLength(NULL, params, &np);
	if (np > 0) {
	    return NULL;
	}
    }
    if (Tcl_GetEnsembleUnknownHandler(NULL, cmd, &unk) == TCL_OK
	    && unk != NULL && Tcl_GetCharLength(unk) > 0) {
	return NULL;
    }
    (void) Tcl_GetEnsembleFlags(NULL, cmd, &flags);
    (void) Tcl_GetEnsembleMappingDict(NULL, cmd, &map);
    (void) Tcl_GetEnsembleSubcommandList(NULL, cmd, &list);
    (void) Tcl_GetEnsembleNamespace(NULL, cmd, &ns);
    if (list != NULL && Tcl_ListObjLength(NULL, list, &nc) == TCL_OK
	    && nc > 0) {
	Tcl_ListObjGetElements(NULL, list, &nc, &cv);
    } else if (map != NULL) {
	Tcl_DictSearch ds;
	Tcl_Obj *key;
	int done;

	list = Tcl_NewListObj(0, NULL);
	Tcl_IncrRefCount(list);
	Tcl_DictObjFirst(NULL, map, &ds, &key, NULL, &done);
	for (; !done; Tcl_DictObjNext(&ds, &key, NULL, &done)) {
	    Tcl_ListObjAppendElement(NULL, list, key);
	}
	Tcl_DictObjDone(&ds);
	Tcl_ListObjGetElements(NULL, list, &nc, &cv);
	Tcl_DecrRefCount(list);		/* gardée par les clés du dict */
	list = NULL;
	if (nc == 0) {
	    return NULL;
	}
    } else if (ns != NULL) {
	/* les commandes exportées de l'espace de noms de l'ensemble */
	Namespace *nsPtr = (Namespace *) ns;
	Tcl_HashSearch hs;
	Tcl_HashEntry *h;
	Tcl_Obj *pats = Tcl_NewListObj(0, NULL), **pv;
	Tcl_Size np, q;

	Tcl_IncrRefCount(pats);
	if (Tcl_AppendExportList(NULL, ns, pats) != TCL_OK
		|| Tcl_ListObjGetElements(NULL, pats, &np, &pv) != TCL_OK
		|| np == 0) {
	    Tcl_DecrRefCount(pats);
	    return NULL;
	}
	list = Tcl_NewListObj(0, NULL);
	for (h = Tcl_FirstHashEntry(&nsPtr->cmdTable, &hs); h != NULL;
		h = Tcl_NextHashEntry(&hs)) {
	    const char *cn = (const char *) Tcl_GetHashKey(&nsPtr->cmdTable, h);

	    for (q = 0; q < np; q++) {
		if (Tcl_StringMatch(cn, Tcl_GetString(pv[q]))) {
		    Tcl_ListObjAppendElement(NULL, list,
			    Tcl_NewStringObj(cn, -1));
		    break;
		}
	    }
	}
	Tcl_DecrRefCount(pats);
	Tcl_IncrRefCount(list);
	own = list;
	Tcl_ListObjGetElements(NULL, list, &nc, &cv);
	if (nc == 0) {
	    Tcl_DecrRefCount(own);
	    return NULL;
	}
    } else {
	return NULL;
    }
    for (k = 0; k < nc; k++) {
	const char *c = Tcl_GetString(cv[k]);

	if (strcmp(c, sw) == 0) {
	    found = cv[k];
	    nfound = 1;
	    break;
	}
	if ((flags & TCL_ENSEMBLE_PREFIX) && strncmp(c, sw, (size_t) sl) == 0) {
	    found = cv[k];
	    nfound++;
	}
    }
    if (nfound != 1) {
	Tcl_Obj *names = Tcl_NewListObj(nc, cv);

	Tcl_IncrRefCount(names);
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("%s subcommand \"%s\": must "
		"be one of %s", nfound ? "ambiguous" : "unknown", sw,
		Tcl_GetString(names)));
	Tcl_DecrRefCount(names);
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "SUBCOMMAND",
		(char *) NULL);
	*errPtr = 1;
	if (own != NULL) {
	    Tcl_DecrRefCount(own);
	}
	return NULL;
    }
    Tcl_IncrRefCount(found);
    if (own != NULL) {
	Tcl_DecrRefCount(own);
    }
    if (map != NULL) {
	Tcl_Obj *to = NULL;

	if (Tcl_DictObjGet(NULL, map, found, &to) == TCL_OK && to != NULL) {
	    Tcl_Obj **tv;
	    Tcl_Size tn;

	    if (Tcl_ListObjGetElements(NULL, to, &tn, &tv) == TCL_OK && tn > 0) {
		target = tv[0];
		Tcl_IncrRefCount(target);
		if (tn > 1) {
		    *mapPtr = Tcl_NewListObj(tn - 1, tv + 1);
		}
		Tcl_DecrRefCount(found);
		return target;
	    }
	}
    }
    if (ns != NULL) {
	target = Tcl_ObjPrintf("%s::%s", strcmp(ns->fullName, "::") == 0 ? ""
		: ns->fullName, Tcl_GetString(found));
	Tcl_IncrRefCount(target);
    }
    Tcl_DecrRefCount(found);
    return target;
}

/*
 * Le préfixe (déjà qualifié, privé) contre sa cible : ses mots contre les
 * paramètres qu'ils remplissent, la sous-commande d'un ensemble, et la
 * signature de la famille verb(signature, retour) de root. Une procédure,
 * une lambda, un alias et un ensemble (suivis) se vérifient ; les autres
 * espèces attendent l'appel. Une procédure typée qui a des options reçoit un
 * « -- » après les options de son préfixe : les valeurs ajoutées par le
 * receveur ne sont jamais lues comme des options (même sans signature).
 */
int
TclVerbCheckSignature(Tcl_Interp *interp, const TclType *root, Tcl_Obj *prefix,
	int *needsCallPtr)
{
    Tcl_Obj *sigText = NULL, *retText = NULL, **v, *words, *name;
    Tcl_Size n, fa = 0, m, depth = 0, k, *idx;
    VerbParams exp, tgt;
    const TclType *expRet = NULL, *tgtRet = NULL;
    Tcl_Command cmd;
    int rc = TCL_OK, hasSig = 0, foreign = 0;

    *needsCallPtr = 0;
    memset(&exp, 0, sizeof(exp));
    if (root->familyArgs != NULL
	    && Tcl_ListObjLength(NULL, root->familyArgs, &fa) == TCL_OK
	    && fa >= 2) {
	Tcl_ListObjIndex(NULL, root->familyArgs, 0, &sigText);
	Tcl_ListObjIndex(NULL, root->familyArgs, 1, &retText);
	hasSig = (Tcl_GetCharLength(sigText) > 0
		|| Tcl_GetCharLength(retText) > 0);
    }
    if (hasSig) {
	if (Tcl_GetCharLength(retText) > 0) {
	    expRet = TclTypeParse(interp, Tcl_GetString(retText), -1);
	    if (expRet == NULL) {
		return TCL_ERROR;
	    }
	}
	if (VPFromText(interp, sigText, &exp) != TCL_OK) {
	    return TCL_ERROR;
	}
    }
    if (Tcl_ListObjGetElements(interp, prefix, &n, &v) != TCL_OK || n == 0) {
	VPFree(&exp);
	return TCL_ERROR;
    }
    /* les mots qui suivent la commande visée, et leur place au préfixe */
    name = v[0];
    Tcl_IncrRefCount(name);
    words = Tcl_NewListObj(n - 1, v + 1);
    Tcl_IncrRefCount(words);
    idx = (Tcl_Size *) Tcl_Alloc(sizeof(Tcl_Size) * (n + 1024));
    for (k = 1; k < n; k++) {
	idx[k - 1] = k;
    }
    while (1) {
	Command *cmdPtr;
	Proc *procPtr;
	const char *nm = Tcl_GetString(name);
	Tcl_Obj **wv;
	Tcl_Size wn;

	Tcl_ListObjGetElements(NULL, words, &wn, &wv);
	m = wn;
	cmd = Tcl_FindCommand(interp, nm, NULL, TCL_GLOBAL_ONLY);
	if (cmd == NULL) {
	    if (hasSig) {
		rc = VPMatch(interp, nm, NULL, m, &exp, NULL, expRet,
			needsCallPtr);
	    }
	    break;			/* unresolved : à l'appel */
	}
	cmd = TclGetOriginalCommand(cmd) ? TclGetOriginalCommand(cmd) : cmd;
	cmdPtr = (Command *) cmd;
	if ((procPtr = TclIsProc(cmdPtr)) != NULL) {
	    TclTypedSig *sig = (TclTypedSig *) procPtr->typedSig;
	    Tcl_Size first = 0;

	    if (sig != NULL && sig->n >= 0 && sig->nopts > 0) {
		/* les options en tête des mots, puis « -- » */
		Tcl_Obj **tv = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *)
			* (wn + 1));
		int dd;

		tv[0] = name;
		memcpy(tv + 1, wv, sizeof(Tcl_Obj *) * wn);
		first = ProcOptWalk(sig, tv, wn + 1, &dd) - 1;
		Tcl_Free((void *) tv);
		if (!dd && first == wn && !foreign) {
		    Tcl_Obj *d = Tcl_NewStringObj("--", 2);

		    Tcl_ListObjAppendElement(NULL, prefix, d);
		}
		if (first > wn) {
		    first = wn;
		}
	    }
	    if (VPFromProc(interp, procPtr, &tgt, &tgtRet) == TCL_OK) {
		Tcl_Obj *pw = Tcl_NewListObj(wn - first, wv + first);

		Tcl_IncrRefCount(pw);
		m = wn - first;
		rc = VPCheckPrefix(interp, nm, &tgt, pw, idx + first, prefix);
		Tcl_DecrRefCount(pw);
		if (rc == TCL_OK && hasSig) {
		    rc = VPMatch(interp, nm, &tgt, m, &exp, tgtRet, expRet,
			    needsCallPtr);
		}
		VPFree(&tgt);
	    }
	    break;
	}
	if (strcmp(nm, "::apply") == 0 && wn >= 1) {
	    Tcl_Obj **lv;
	    Tcl_Size ln;

	    if (Tcl_ListObjGetElements(NULL, wv[0], &ln, &lv) == TCL_OK
		    && ln >= 2 && VPFromText(interp, lv[0], &tgt) == TCL_OK) {
		Tcl_Obj *pw = Tcl_NewListObj(wn - 1, wv + 1);

		Tcl_IncrRefCount(pw);
		rc = VPCheckPrefix(interp, "lambda", &tgt, pw, idx + 1, prefix);
		Tcl_DecrRefCount(pw);
		if (rc == TCL_OK && hasSig) {
		    rc = VPMatch(interp, "lambda", &tgt, wn - 1, &exp, NULL,
			    expRet, needsCallPtr);
		}
		VPFree(&tgt);
	    } else {
		Tcl_ResetResult(interp);
	    }
	    break;
	}
	if (Tcl_IsEnsemble(cmd) && wn >= 1 && depth++ < 16) {
	    /* un ensemble : sa sous-commande, puis la commande visée */
	    Tcl_Obj *map = NULL, *tn;
	    int err;

	    tn = EnsembleTarget(interp, cmd, wv[0], &map, &err);
	    if (err) {
		Tcl_Obj *msg = Tcl_ObjPrintf("verb %s: %s", nm,
			Tcl_GetString(Tcl_GetObjResult(interp)));

		Tcl_SetObjResult(interp, msg);
		rc = TCL_ERROR;
		break;
	    }
	    if (tn != NULL && map != NULL) {
		Tcl_Size ml = 0;

		Tcl_ListObjLength(NULL, map, &ml);
		if (wn + ml >= n + 1000) {
		    Tcl_DecrRefCount(tn);
		    tn = NULL;
		}
	    }
	    if (tn != NULL) {
		Tcl_Size mn = 0, j;
		Tcl_Obj *nw = Tcl_NewListObj(0, NULL);

		if (map != NULL) {
		    Tcl_IncrRefCount(map);
		    Tcl_ListObjLength(NULL, map, &mn);
		    Tcl_ListObjAppendList(NULL, nw, map);
		    Tcl_DecrRefCount(map);
		}
		Tcl_ListObjReplace(NULL, nw, mn, 0, wn - 1, wv + 1);
		/* les places : -1 pour les mots de l'ensemble */
		memmove(idx + mn, idx + 1, sizeof(Tcl_Size) * (wn - 1));
		for (j = 0; j < mn; j++) {
		    idx[j] = -1;
		}
		Tcl_DecrRefCount(words);
		words = nw;
		Tcl_IncrRefCount(words);
		Tcl_DecrRefCount(name);
		name = tn;
		foreign = 1;
		continue;
	    }
	}
	{
	    /* un alias : sa cible et ses mots, puis le reste du préfixe */
	    Tcl_Interp *ti = NULL;
	    const char *tc = NULL;
	    Tcl_Size ac = 0, j;
	    Tcl_Obj **av = NULL;
	    const char *an = (nm[0] == ':' && nm[1] == ':'
		    && strstr(nm + 2, "::") == NULL) ? nm + 2 : nm;

	    if (depth++ < 16 && Tcl_GetAliasObj(interp, an, &ti, &tc, &ac,
		    &av) == TCL_OK && ti == interp && wn + ac < n + 1000) {
		Tcl_Obj *nw = Tcl_NewListObj(ac, av);

		Tcl_ListObjAppendList(NULL, nw, words);
		memmove(idx + ac, idx, sizeof(Tcl_Size) * wn);
		for (j = 0; j < ac; j++) {
		    idx[j] = -1;
		}
		Tcl_DecrRefCount(words);
		words = nw;
		Tcl_IncrRefCount(words);
		Tcl_DecrRefCount(name);
		name = Tcl_NewStringObj(tc, -1);
		Tcl_IncrRefCount(name);
		foreign = 1;
		continue;
	    }
	    Tcl_ResetResult(interp);
	}
	if (hasSig) {			/* native, ensemble... : à l'appel */
	    rc = VPMatch(interp, nm, NULL, m, &exp, NULL, expRet,
		    needsCallPtr);
	}
	break;
    }
    Tcl_DecrRefCount(name);
    Tcl_DecrRefCount(words);
    Tcl_Free(idx);
    VPFree(&exp);
    return rc;
}

/*
 * Étape 3 : le contrat à l'appel. Un verbe dont la signature reste à
 * vérifier passe par
 *	::tcl::verb::call SIGNATURE RETOUR PRÉFIXE ?arg ...?
 * un préfixe ordinaire (lsort, after, trace, {*} l'appellent sans le
 * savoir) : les arguments lus dans les types de la signature, la cible
 * appelée (au niveau de l'appelant : pas de cadre), son retour vérifié. Un
 * lien (un nom de variable) et un mot qui porte une tête passent tels quels.
 */
int
TclVerbCallObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    VerbParams exp;
    const TclType *expRet = NULL;
    const VPar **ea;
    Tcl_Obj **pv, **cv;
    Tcl_Size pn, k, nargs = objc - 4;
    int rc;
    const char *who;

    if (objc < 4) {
	Tcl_WrongNumArgs(interp, 1, objv, "signature return prefix ?arg ...?");
	return TCL_ERROR;
    }
    if (Tcl_ListObjGetElements(interp, objv[3], &pn, &pv) != TCL_OK
	    || pn == 0) {
	return TCL_ERROR;
    }
    who = Tcl_GetString(pv[0]);
    if (VPFromText(interp, objv[1], &exp) != TCL_OK) {
	return TCL_ERROR;
    }
    if (Tcl_GetCharLength(objv[2]) > 0) {
	expRet = TclTypeParse(interp, Tcl_GetString(objv[2]), -1);
	if (expRet == NULL) {
	    VPFree(&exp);
	    return TCL_ERROR;
	}
    }
    ea = (const VPar **) Tcl_Alloc(sizeof(VPar *) * (nargs + 1));
    if (!VPAssign(&exp, nargs, ea)) {
	Tcl_Obj *r = VPRange(VPMin(&exp), VPMax(&exp));

	Tcl_IncrRefCount(r);
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("verb %s called with %"
		TCL_SIZE_MODIFIER "d argument%s, its signature gives %s", who,
		nargs, nargs == 1 ? "" : "s", Tcl_GetString(r)));
	Tcl_DecrRefCount(r);
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "CALL", (char *) NULL);
	Tcl_Free((void *) ea);
	VPFree(&exp);
	return TCL_ERROR;
    }
    cv = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (pn + nargs + 1));
    for (k = 0; k < pn; k++) {
	cv[k] = pv[k];
	Tcl_IncrRefCount(cv[k]);
    }
    for (k = 0; k < nargs; k++) {
	const TclType *at = ea[k]->isVar ? NULL : ea[k]->tp;
	Tcl_Obj *a = objv[4 + k];

	if (at != NULL && !TCL_WORD_P(a)) {
	    /* un mot qui porte une tête ({~}^b) passe tel quel : c'est la
	     * rection de la cible qui le lit */
	    a = TclTypedConform(interp, (TclType *) at, a);
	    if (a != NULL) {
		a = TclNewAnnotated(interp, (TclType *) at, -1, a);
	    }
	    if (a == NULL) {
		Tcl_Size j;

		Tcl_SetObjResult(interp, Tcl_ObjPrintf("verb %s: argument %"
			TCL_SIZE_MODIFIER "d (%s): %s", who, k + 1,
			ea[k]->name, Tcl_GetString(Tcl_GetObjResult(interp))));
		for (j = 0; j < pn + k; j++) {
		    Tcl_DecrRefCount(cv[j]);
		}
		Tcl_Free(cv);
		Tcl_Free((void *) ea);
		VPFree(&exp);
		return TCL_ERROR;
	    }
	}
	cv[pn + k] = a;
	Tcl_IncrRefCount(a);
    }
    Tcl_Free((void *) ea);
    VPFree(&exp);
    rc = Tcl_EvalObjv(interp, pn + nargs, cv, 0);
    for (k = 0; k < pn + nargs; k++) {
	Tcl_DecrRefCount(cv[k]);
    }
    Tcl_Free(cv);
    if (rc == TCL_OK && expRet != NULL) {
	Tcl_Obj *r = Tcl_GetObjResult(interp), *t;

	Tcl_IncrRefCount(r);
	t = TclTypedConform(interp, (TclType *) expRet, r);
	if (t == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("verb %s returned \"%s\": "
		    "%s", who, Tcl_GetString(r),
		    Tcl_GetString(Tcl_GetObjResult(interp))));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "VERB", "RETURN",
		    (char *) NULL);
	    Tcl_DecrRefCount(r);
	    return TCL_ERROR;
	}
	Tcl_DecrRefCount(r);
	/* TclTypedConform rend le contenu validé : la valeur, typée */
	Tcl_SetObjResult(interp, TclNewAnnotated(interp, (TclType *) expRet,
		-1, t));
    }
    return rc;
}
