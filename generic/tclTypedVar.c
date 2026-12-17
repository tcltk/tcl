/*
 * tclTypedVar.c --
 *
 *	Variables typées et commande "set" annotée (spécification §8, §9).
 *
 *	Le type d'une variable se lit dans la valeur qu'elle contient (un
 *	objet annoté). Le bit VAR_TYPED ne sert qu'à désactiver les chemins
 *	directs du bytecode. Il n'y a plus de table "Var* -> type".
 *
 *	Règles de typage :
 *	  1. Adoption   : une valeur typée garde son type ; une variable sans
 *	     type adopte celui de la valeur, qui devient son contrat.
 *	  2. Déclaration: {T}nom fixe ou remplace le contrat, puis stocke.
 *	  3. Contrat collant : écriture brute -> reçoit le type de la
 *	     variable ; écriture typée du même type -> passe ; autre type ->
 *	     erreur.
 *	  4. Type vide  : {}$x retire le type d'une valeur, {}nom libère le
 *	     contrat d'une variable ; unset le libère aussi.
 */

#include "tclTypes.h"
#include "tclAnnotInt.h"

static void
Mismatch(Tcl_Interp *interp, const TclType *expected, const TclType *got)
{
    if (interp != NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"type mismatch: expected %s but got %s (use an explicit cast)",
		expected->name, got->name));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "MISMATCH", (char *) NULL);
    }
}


/*
 * v17d : une valeur typée d'un autre type que tp, qui n'y entre pas
 * d'elle-même : la variante qui a son type, ou une règle déclarée
 * (TclTypeCastImplicit). Rend la valeur de type tp (compte 0), ou NULL :
 * l'erreur de la règle, ou le désaccord des types.
 */
static Tcl_Obj *
ImplicitTo(Tcl_Interp *interp, TclType *tp, TclType *at, Tcl_Obj *arg)
{
    Tcl_Obj *r = NULL;
    int rc;

    if (at != NULL && TclTypeIsVerb(tp) && TclTypeIsVerb(at)) {
	/* 14 décembre : un verbe d'une autre signature (ou sans) : son
	 * préfixe relu contre ce type (déroulé, vérifié, remis sous contrat) */
	Tcl_Obj *c = NULL, *copy;
	TclType *root = (TclType *) TclTypeSumRoot(tp);
	int v = -1, hint = (tp->variantOf != NULL) ? (int) tp->variantIdx : -1;

	(void) TclAnnotInfo(arg, &c, NULL, NULL, NULL);
	copy = Tcl_DuplicateObj(c != NULL ? c : arg);
	Tcl_IncrRefCount(copy);
	if (TclTypeComplete(interp, root, copy, hint, &v) != TCL_OK) {
	    Tcl_DecrRefCount(copy);
	    return NULL;
	}
	r = TclNewAnnotated(interp, root, v, copy);
	Tcl_DecrRefCount(copy);
	return r;
    }
    rc = TclTypeCastImplicit(interp, arg, tp, &r);
    if (rc == TCL_OK) {
	if (r == arg) {
	    r = Tcl_DuplicateObj(arg);
	}
	return r;
    }
    if (rc == TCL_CONTINUE) {
	Mismatch(interp, tp, at);
    }
    return NULL;
}

/*
 * set {}y $x range la valeur sans rien résoudre : pendant cette écriture,
 * le chemin d'écriture ne doit pas appeler le résolveur. Compteur propre
 * au thread (un interpréteur ne quitte pas son thread).
 */
typedef struct {
    int suspended;
    int declaring;	/* 6 décembre : une déclaration range une valeur
			 * sur laquelle elle a empilé son type : il est à
			 * lire (ce n'est pas un rangement sans type) */
} SettleState;
static Tcl_ThreadDataKey settleKey;

static int
SettleSuspended(void)
{
    SettleState *st = (SettleState *) Tcl_GetThreadData(&settleKey,
	    sizeof(SettleState));

    return st->suspended > 0;
}

static void
SettleSuspend(int delta)
{
    SettleState *st = (SettleState *) Tcl_GetThreadData(&settleKey,
	    sizeof(SettleState));

    st->suspended += delta;
}

static int
SettleDeclaring(int delta)
{
    SettleState *st = (SettleState *) Tcl_GetThreadData(&settleKey,
	    sizeof(SettleState));

    st->declaring += delta;
    return st->declaring > 0;
}

/*
 * Fabrique, à partir de "arg", une valeur annotée de type tp (objet neuf,
 * refcount 0) ou NULL. Sert aux écritures sous contrat.
 */
static int PlainElemType(const TclType *tp, int depth);

/*
 * v16w : les éléments étiquetés ({b:}3) d'une liste de sommes, mis dans la
 * liste par lappend ou linsert (qui reçoivent le mot) : l'étiquette nomme la
 * variante, l'élément devient "b 3". list est privée (modifiable).
 */
static int
LabeledElems(Tcl_Interp *interp, TclType *tp, Tcl_Obj *list)
{
    Tcl_Size n, i;
    Tcl_Obj **ev, *lab, *e;

    if (tp->kind != TCLT_LIST || tp->elem == NULL || !TclSumLabeled(tp->elem)
	    || TclListObjGetElements(NULL, list, &n, &ev) != TCL_OK) {
	return TCL_OK;
    }
    for (i = 0; i < n; i++) {
	if (!TclIsAnnotated(ev[i]) || (lab = TclAnnotLabelOf(ev[i])) == NULL) {
	    continue;
	}
	Tcl_DecrRefCount(lab);
	e = TclTypedConform(interp, tp->elem, ev[i]);
	if (e == NULL) {
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(e);
	Tcl_ListObjReplace(NULL, list, i, 1, 1, &e);
	Tcl_DecrRefCount(e);
	TclListObjGetElements(NULL, list, &n, &ev);
    }
    return TCL_OK;
}

/*
 * v18b : une valeur de S/v (ou S/v/w : sa charge garde sa variante),
 * rangée comme une valeur de S, de variante v. Neuve, sans référence.
 */
static Tcl_Obj *
AsRootValue(Tcl_Interp *interp, TclType *vt, Tcl_Obj *val)
{
    Tcl_Obj *t = TclNewAnnotated(interp, vt, (int) vt->variantIdx,
	    TCL_ANNOT_CONTENT(val)), *r;

    Tcl_IncrRefCount(t);
    r = TclNewAnnotated(interp, TclTypeSumRoot(vt), (int) vt->variantIdx,
	    TCL_ANNOT_CONTENT(t));
    Tcl_DecrRefCount(t);
    return r;
}

/*
 * v18b : {/v/w}x : l'étiquette d'une variante suivie d'une chaîne de
 * membres ; le type de la charge restreint par cette chaîne (ft si
 * l'étiquette n'en a pas), NULL et un message si elle ne nomme rien.
 */
static TclType *
LabelRestType(Tcl_Interp *interp, TclType *ft, Tcl_Obj *arg)
{
    Tcl_Obj *lab = TclAnnotLabelOf(arg), *raw = NULL;
    const char *t, *sl;
    Tcl_Size l;
    TclType *r = ft;

    if (lab == NULL && TclAnnotInfo(arg, NULL, NULL, NULL, &raw) == 2
	    && raw != NULL && Tcl_GetString(raw)[0] == '/') {
	lab = raw;			/* l'annotation brute : l'étiquette */
	Tcl_IncrRefCount(lab);
    }
    if (lab == NULL) {
	return ft;
    }
    t = Tcl_GetStringFromObj(lab, &l);
    sl = (l > 1) ? (const char *) memchr(t + 1, '/', l - 1) : NULL;
    if (sl != NULL) {
	r = TclTypeMember(interp, NULL, ft, sl, l - (sl - t));
    }
    Tcl_DecrRefCount(lab);
    return r;
}

static Tcl_Obj *
MakeTyped(Tcl_Interp *interp, TclType *tp, Tcl_Obj *arg, int prefer)
{
    int status, variant = -1, outVariant = -1, dropTop = 0;
    TclType *at;
    Tcl_Obj *content, *copy, *res, *pend, *rest;
    Tcl_Size np = 0;

    if (TclAnnotResolve(interp, arg, tp, &status, &at, &variant, &content)
	    != TCL_OK) {
	return NULL;
    }
    if (status == TCLA_TYPED) {
	if (TclTypeSame(at, tp)) {
	    return Tcl_DuplicateObj(arg);
	}
	/* Élargissement (int(u,8) -> int), ou nominal qui s'efface devant le
	 * générique (px -> int, dist -> mm) : même contenu, type du contrat. */
	if (!TclTypeEnters(tp, at)) {
	    return ImplicitTo(interp, tp, at, arg);	/* v17d */
	}
    }
    if (status == TCLA_RAW) {
	if (!TclTypeEnters(tp, at)) {
	    Mismatch(interp, tp, at);
	    return NULL;
	}
	outVariant = variant;		/* balise explicite, ou -1 */
	dropTop = TclAnnotIsNoteOnly(arg);	/* {d}$v : la note est lue */
    }
    if (status == TCLA_PLAIN && (tp->kind == TCLT_INT
	    || tp->kind == TCLT_DOUBLE) && !TclIsAnnotated(arg)) {
	/* v16s : un nombre nu sous contrat int / double : rien à compléter,
	 * le contenu est partagé (une valeur est immuable) */
	if (TclTypeValidate(interp, tp, content, -1, NULL) != TCL_OK) {
	    return NULL;
	}
	return TclNewAnnotatedShared(interp, tp, -1, content);
    }
    if (outVariant < 0 && prefer >= 0 && tp->kind == TCLT_SUM) {
	/* Variantes également strictes : la variante courante départage. */
	outVariant = -2 - prefer;
    }
    copy = Tcl_DuplicateObj(content);
    if (LabeledElems(interp, tp, copy) != TCL_OK) {
	TclDiscard(copy);
	return NULL;
    }
    /* Valide (arité, clés) et ajoute les valeurs par défaut des clés
     * manquantes : dict(x?=0). */
    if ((status == TCLA_TYPED
	    ? TclTypeComplete(interp, tp, copy, outVariant, &variant)
	    : TclTypeCompleteBare(interp, tp, copy, outVariant, &variant))
	    != TCL_OK) {
	TclDiscard(copy);
	return NULL;
    }
    res = TclNewAnnotated(interp, tp, variant, copy);
    TclDiscard(copy);
    /* La pile d'annotations non résolues suit la valeur (int@px). */
    pend = TclAnnotPending(arg);
    Tcl_IncrRefCount(pend);
    Tcl_ListObjLength(NULL, pend, &np);
    if (dropTop && np > 0) {
	Tcl_ListObjReplace(NULL, pend, np - 1, 1, 0, NULL);
	np--;
    }
    if (np > 0) {
	rest = TclAnnotWithPending(res, pend);
	if (rest != res) {
	    TclDiscard(res);
	    res = rest;
	}
    }
    Tcl_DecrRefCount(pend);
    rest = TclAnnotKeepExpired(res, arg);	/* v16m */
    if (rest != res) {
	TclDiscard(res);
	res = rest;
    }
    return res;
}

/* --------------------------------------------------------------------
 * Chemin d'écriture : à appeler en tête de TclPtrSetVarIdx, varPtr étant
 * résolu (liens suivis). Remplace *valuePtrPtr par la valeur à stocker.
 * Si *tmpPtrPtr est non NULL au retour, l'appelant doit faire
 * Tcl_DecrRefCount(*tmpPtrPtr) APRÈS le stockage.
 * -------------------------------------------------------------------- */

/*
 * v18k : int, double, ou un nominal sur eux ({mm}, type def mm int) sans
 * prédicat, bornes, représentation binaire, famille ni méta : un nombre nu
 * du bon genre y entre sans autre vérification (écrit sur place).
 */
static int
SimpleNumericContract(const TclType *tp)
{
    int depth;

    for (depth = 0; tp != NULL && depth < 16; depth++) {
	if ((tp->kind != TCLT_INT && tp->kind != TCLT_DOUBLE)
		|| tp->refine || tp->bitWidth != 0 || tp->binKind != 0
		|| tp->binLink != NULL || tp->pred != NULL
		|| tp->metaMask != 0 || tp->family != NULL) {
	    return 0;
	}
	if (!tp->nominal || tp->under == NULL || tp->under == tp) {
	    return !tp->nominal;
	}
	tp = tp->under;
    }
    return 0;
}

/* v18m : pour le profil des types */
int
TclTypeSimpleNumeric(const TclType *tp)
{
    return SimpleNumericContract(tp);
}

int
TclTypedVarPrepareWrite(Tcl_Interp *interp, Var *varPtr,
	Tcl_Obj **valuePtrPtr, int *flagsPtr, Tcl_Obj **tmpPtrPtr)
{
    Tcl_Interp *errInterp = (*flagsPtr & TCL_LEAVE_ERR_MSG) ? interp : NULL;
    Tcl_Obj *value = *valuePtrPtr, *cur = NULL, *curContent = NULL, *res;
    Tcl_Obj *content;
    TclType *contract = NULL, *at;
    int variant = -1, status, avar;

    *tmpPtrPtr = NULL;
    if (!(varPtr->flags & VAR_CONTRACT) && !(*flagsPtr & TCL_APPEND_VALUE)
	    && TclAnnotIsSettled(value)) {
	return TCL_OK;		/* variable libre, valeur typée sans note :
				 * rien à résoudre (variable de boucle) */
    }
    if (varPtr->flags & VAR_CONTRACT) {
	cur = varPtr->value.objPtr;
	if (cur == NULL
		|| TclAnnotInfo(cur, &curContent, &contract, &variant, NULL)
			!= 1) {
	    varPtr->flags &= ~(VAR_TYPED|VAR_CONTRACT);	/* bit orphelin */
	    contract = NULL;
	}
    }

    /*
     * 23/11 : {double}x ou {int}x (types simples) qui reçoit un nombre nu de
     * son genre (le résultat d'expr) : si la variable est seule à tenir sa
     * valeur et son contenu, le nombre est écrit dedans. Aucun objet neuf,
     * aucune vérification à refaire (un double est un double).
     */
    if (contract != NULL && variant < 0 && !(*flagsPtr & TCL_APPEND_VALUE)
	    && (TclTypeProfileOf(contract)->flags & TCLTP_NUMERIC)
	    && curContent != NULL
	    && !Tcl_IsShared(cur) && !Tcl_IsShared(curContent)
	    && TclAnnotIsSettled(cur) && !TclIsAnnotated(value)
	    && ((contract->kind == TCLT_DOUBLE
		&& TclHasInternalRep(value, &tclDoubleType)
		&& TclHasInternalRep(curContent, &tclDoubleType))
	    || (contract->kind == TCLT_INT
		&& TclHasInternalRep(value, &tclIntType)
		&& TclHasInternalRep(curContent, &tclIntType)))) {
	if (TclAnnotIsPlainTyped(cur)) {
	    if (contract->kind == TCLT_DOUBLE) {
		curContent->internalRep.doubleValue
			= value->internalRep.doubleValue;
	    } else {
		curContent->internalRep.wideValue
			= value->internalRep.wideValue;
	    }
	    TclInvalidateStringRep(curContent);
	    TclInvalidateStringRep(cur);
	    *valuePtrPtr = cur;
	    return TCL_OK;
	}
    }

    /*
     * v16s : une valeur déjà du type du contrat, sans note (un échange
     * (y1, y2) = ($y2, $y1) entre variables typées) : rangée telle quelle,
     * sans copie ni revalidation.
     */
    if (contract != NULL && !(*flagsPtr & TCL_APPEND_VALUE)
	    && TclIsAnnotated(value) && TclAnnotIsSettled(value)) {
	TclType *vt = NULL;

	if (TclAnnotInfo(value, NULL, &vt, NULL, NULL) == 1
		&& (vt == contract || (vt != NULL
		&& TclTypeFamily(vt) == TclTypeFamily(contract)))) {
	    /* (24/11 : ou une autre forme du même type : une variable passe
	     * d'une disposition à l'autre sans conversion ; seul un {T}
	     * écrit, ou le C, exige une forme) */
	    return TCL_OK;
	}
    }

    /*
     * Le constructeur résout la pile de la valeur (TclAnnotSettle) : les
     * annotations qui se résolvent sont dépilées depuis la plus récente,
     * la plus récente donne le cast. set {}y $x l'a déjà fait sans rien
     * résoudre (SettleSuspended).
     */
    if (TclIsAnnotated(value) && !(*flagsPtr & TCL_APPEND_VALUE)
	    && !SettleSuspended()) {
	Tcl_Obj *settled;

	if (TclAnnotSettle(interp, value, contract,
		(contract == NULL && !SettleDeclaring(0)) ? TCLA_SETTLE_NOTES : 0,
		&settled) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (settled != value) {
	    Tcl_IncrRefCount(settled);
	    value = settled;
	    *valuePtrPtr = settled;
	    *tmpPtrPtr = settled;
	}
	{
	    /* v16l : une étiquette {nom:} que personne n'a lue ne se range
	     * pas (comme une annotation locale écrite sur la valeur). */
	    Tcl_Obj *lab = TclAnnotLabelOf(value);

	    if (lab != NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"local annotation {%s} cannot be stored by \"set\": "
			"it only applies between a caller and the command it "
			"calls", Tcl_GetString(lab)));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "LOCALANNOT",
			(char *) NULL);
		Tcl_DecrRefCount(lab);
		return TCL_ERROR;
	    }
	}
    }

    if (contract == NULL) {
	/*
	 * Variable sans type : elle adopte le type de la valeur (s'il y en
	 * a un), qui devient son contrat ; la pile restante suit la valeur.
	 */
	(void) status;
	(void) at;
	(void) avar;
	(void) content;
	return TCL_OK;
    }

    /* Variable typée : le contrat est le type de la valeur courante. */
    if (*flagsPtr & TCL_APPEND_VALUE) {
	/* append / lappend : valider le RÉSULTAT, pas le delta. */
	Tcl_Obj *add = value, *sum, *settledAdd = NULL, *lab0 = NULL;
	int rc;

	if ((*flagsPtr & TCL_LIST_ELEMENT) && cur != NULL
		&& TclTypedIsCommand(cur)) {
	    /* 13 déc. : lappend à un appel sous contrat command : l'élément
	     * est un mot d'appel (sa tête gardée, la rection du verbe
	     * vérifiée) ; la variante en liste est gardée (TclAnnotSetContent).
	     * Un appel /s ou /e n'est pas en forme de liste. */
	    if (TclCommandListForm(errInterp, cur) != TCL_OK) {
		return TCL_ERROR;
	    }
	    res = Tcl_DuplicateObj(cur);
	    if (Tcl_ListObjAppendElement(errInterp, res, value) != TCL_OK) {
		TclDiscard(res);
		return TCL_ERROR;
	    }
	    *flagsPtr &= ~(TCL_APPEND_VALUE | TCL_LIST_ELEMENT);
	    goto store;
	}
	if (TclAnnotResolve(interp, value, contract, &status, &at, &avar,
		&content) != TCL_OK) {
	    return TCL_ERROR;
	}
	if ((*flagsPtr & TCL_LIST_ELEMENT) && contract->kind == TCLT_LIST
		&& contract->elem != NULL && TclSumLabeled(contract->elem)
		&& (lab0 = TclAnnotLabelOf(value)) != NULL) {
	    /* v16w : lappend L {b:}3 dans une liste de sommes : l'étiquette
	     * (lue par lappend, qui reçoit le mot) fait l'élément "b 3" */
	    Tcl_DecrRefCount(lab0);
	    settledAdd = TclTypedConform(interp, contract->elem, value);
	    if (settledAdd == NULL) {
		return TCL_ERROR;
	    }
	    Tcl_IncrRefCount(settledAdd);
	    add = settledAdd;
	} else if (status == TCLA_TYPED && (*flagsPtr & TCL_LIST_ELEMENT)
		&& contract->kind == TCLT_LIST && contract->elem != NULL
		&& contract->elem->variantOf != NULL) {
	    /* v18b : lappend à list.S/v : l'élément y entre (une autre
	     * variante est refusée, sans règle implicite) */
	    settledAdd = TclTypedConform(interp, contract->elem, value);
	    if (settledAdd == NULL) {
		return TCL_ERROR;
	    }
	    Tcl_IncrRefCount(settledAdd);
	    add = TCL_ANNOT_CONTENT(settledAdd);
	} else if (status == TCLA_PLAIN) {
	    add = content;		/* valeur ordinaire, ou annotation locale */
	} else if (!(contract->kind == TCLT_LIST && contract->elem != NULL
			&& (*flagsPtr & TCL_LIST_ELEMENT)
			&& (TclTypeIsAny(contract->elem)
			    || (contract->elem->kind == TCLT_SUM
				&& status == TCLA_TYPED
				&& TclTypeSumRoot(at)
				== TclTypeSumRoot(contract->elem))))) {
	    add = content;
	} else if (TclAnnotHasFresh(value)) {
	    /* lappend à list.any ou à une liste de sommes : l'annotation
	     * (donc la variante) de l'élément est gardée. v16m : résolue ici,
	     * lappend reçoit le mot (elle expire après la commande). */
	    if (TclAnnotSettle(interp, value, TclTypeIsAny(contract->elem)
		    ? NULL : contract->elem, 0, &settledAdd) != TCL_OK) {
		return TCL_ERROR;
	    }
	    Tcl_IncrRefCount(settledAdd);
	    add = settledAdd;
	}
	/*
	 * lappend dans une liste typée que la variable est seule à tenir (la
	 * boucle « lappend L ... » courante) : l'élément est validé seul, puis
	 * ajouté au contenu même, sans copier ni revalider la liste entière
	 * (temps linéaire au lieu de quadratique). Les éléments déjà là sont
	 * valides. En cas de refus, rien n'a changé et le chemin ordinaire
	 * donne son message.
	 */
	if ((*flagsPtr & TCL_LIST_ELEMENT) && add == content
		&& contract->kind == TCLT_LIST && contract->arity < 0
		&& !(contract->lenRange && contract->lenMax >= 0)
		&& contract->binDyn == NULL && contract->elem != NULL
		&& PlainElemType(contract->elem, 0)
		&& (cur = varPtr->value.objPtr) != NULL && !Tcl_IsShared(cur)
		&& TclAnnotIsSettled(cur) && curContent != NULL
		&& !Tcl_IsShared(curContent)) {
	    Tcl_Obj *e = Tcl_DuplicateObj(add);
	    int ok;

	    /* une référence pendant l'ajout : une liste en cases recopie
	     * l'élément dans ses cases sans le garder */
	    Tcl_IncrRefCount(e);
	    ok = TclTypeComplete(NULL, contract->elem, e, -1, NULL) == TCL_OK;
	    if (ok) {
		/* v17a : l'élément prend son écriture canonique */
		Tcl_Obj *ne = TclTypeNormalizeContent(contract->elem, e);

		if (ne != NULL) {
		    Tcl_IncrRefCount(ne);
		    Tcl_DecrRefCount(e);
		    e = ne;
		}
		ok = Tcl_ListObjAppendElement(NULL, curContent, e) == TCL_OK;
	    }
	    Tcl_DecrRefCount(e);
	    if (ok) {
		TclInvalidateStringRep(cur);	/* chaîne de A = chaîne de V */
		*flagsPtr &= ~(TCL_APPEND_VALUE | TCL_LIST_ELEMENT);
		res = cur;
		goto store;
	    }
	}
	sum = Tcl_DuplicateObj(curContent);
	if (*flagsPtr & TCL_LIST_ELEMENT) {
	    rc = Tcl_ListObjAppendElement(errInterp, sum, add);
	} else {
	    Tcl_AppendObjToObj(sum, add);
	    rc = TCL_OK;
	}
	if (settledAdd != NULL) {
	    Tcl_DecrRefCount(settledAdd);
	}
	if (rc != TCL_OK) {
	    TclDiscard(sum);
	    return TCL_ERROR;
	}
	res = MakeTyped(interp, contract, sum, variant);
	TclDiscard(sum);
	if (res == NULL) {
	    return TCL_ERROR;
	}
	*flagsPtr &= ~(TCL_APPEND_VALUE | TCL_LIST_ELEMENT);
    } else {
	res = MakeTyped(interp, contract, value, variant);
	if (res == NULL) {
	    if (*tmpPtrPtr != NULL) {
		Tcl_DecrRefCount(*tmpPtrPtr);
		*tmpPtrPtr = NULL;
	    }
	    return TCL_ERROR;
	}
    }
  store:
    Tcl_IncrRefCount(res);
    if (*tmpPtrPtr != NULL) {
	Tcl_DecrRefCount(*tmpPtrPtr);	/* la valeur résolue, remplacée */
    }
    *valuePtrPtr = res;
    *tmpPtrPtr = res;
    return TCL_OK;
}

/*
 * Type d'élément « simple » pour lappend sur place : scalaires, produits,
 * listes et dicts de tels types. Pas de somme (variante), de lien var (nom
 * canonique à construire), de list.any, de lien binaire : le chemin
 * ordinaire les construit.
 */
static int
PlainElemType(const TclType *tp, int depth)
{
    Tcl_Size i;

    if (tp == NULL || depth > 16 || tp->binLink != NULL || tp->binTag != NULL
	    || TclTypeIsAny(tp)) {
	return 0;
    }
    switch (tp->kind) {
    case TCLT_INT: case TCLT_DOUBLE: case TCLT_STRING:
	return 1;
    case TCLT_LIST:
	return tp->elem == NULL || PlainElemType(tp->elem, depth + 1);
    case TCLT_DICT:
	return (tp->key == NULL || PlainElemType(tp->key, depth + 1))
		&& (tp->elem == NULL || PlainElemType(tp->elem, depth + 1));
    case TCLT_PRODUCT:
	for (i = 0; i < tp->nfields; i++) {
	    if (!PlainElemType(tp->fields[i].type, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    default:
	return 0;
    }
}

/*
 * Liaison d'un argument de procédure (tclProc.c) : c'est un constructeur.
 * La valeur reçue passe par le résolveur, puis le bit suit la valeur.
 */
int
TclTypedVarBindArg(Tcl_Interp *interp, Var *varPtr)
{
    Tcl_Obj *v = varPtr->value.objPtr, *settled;

    if (v != NULL && TclIsAnnotated(v)) {
	/*
	 * v18h : un paramètre non typé n'est pas un constructeur : l'annotation
	 * écrite sur le mot est une option, que la procédure lit (note get).
	 * Elle expire ici, comme à la fin d'une commande : une écriture dans
	 * le corps ne la résout plus.
	 */
	(void) settled;
	TclAnnotExpireArg(interp, v);
    }
    TclTypedVarAfterStore(varPtr);
    return TCL_OK;
}

/* Après le stockage : le bit suit la valeur effectivement stockée. */
void
TclTypedVarAfterStore(Var *varPtr)
{
    Tcl_Obj *v = varPtr->value.objPtr;

    if (v != NULL && TclAnnotInfo(v, NULL, NULL, NULL, NULL) == 1) {
	varPtr->flags |= VAR_TYPED;
    } else {
	varPtr->flags &= ~(VAR_TYPED|VAR_CONTRACT);
    }
}

/* --------------------------------------------------------------------
 * Variable de boucle : on retire le type avant l'affectation, puisque la
 * variable va recevoir une nouvelle valeur. varPtr doit être résolu
 * (liens suivis). La valeur courante est remplacée par son contenu brut.
 * -------------------------------------------------------------------- */

void
TclTypedVarForget(Var *varPtr)
{
    Tcl_Obj *cur, *content = NULL;

    if (varPtr == NULL || !(varPtr->flags & VAR_TYPED)
	    || TclIsVarArray(varPtr)) {
	return;
    }
    cur = varPtr->value.objPtr;
    if (cur != NULL && TclAnnotInfo(cur, &content, NULL, NULL, NULL) == 1
	    && content != NULL) {
	Tcl_IncrRefCount(content);
	varPtr->value.objPtr = content;
	Tcl_DecrRefCount(cur);
    }
    varPtr->flags &= ~VAR_TYPED;
}

void
TclTypedVarForgetByName(Tcl_Interp *interp, Tcl_Obj *nameObj)
{
    Var *varPtr, *arrayPtr;

    varPtr = TclObjLookupVarEx(interp, nameObj, NULL, 0, "set", 0, 0,
	    &arrayPtr);
    if (varPtr == NULL || arrayPtr != NULL) {
	return;
    }
    while (TclIsVarLink(varPtr)) {
	varPtr = varPtr->value.linkPtr;
    }
    TclTypedVarForget(varPtr);
}

/*
 * v18h : type var NOM : le type de la VARIABLE (son contrat, posé par
 * set {T}nom, un paramètre {T}nom, une déclaration), distinct du type de
 * sa valeur (type get $nom). Chaîne vide : une variable sans contrat.
 */
int
TclTypedVarTypeOf(Tcl_Interp *interp, Tcl_Obj *nameObj)
{
    Var *varPtr, *arrayPtr;
    TclType *contract = NULL;

    varPtr = TclObjLookupVarEx(interp, nameObj, NULL, TCL_LEAVE_ERR_MSG,
	    "read", 0, 1, &arrayPtr);
    if (varPtr == NULL) {
	return TCL_ERROR;
    }
    while (TclIsVarLink(varPtr)) {
	varPtr = varPtr->value.linkPtr;
    }
    if (TclIsVarArray(varPtr)) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"can't read \"%s\": variable is array",
		Tcl_GetString(nameObj)));
	Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "VARNAME",
		Tcl_GetString(nameObj), (char *) NULL);
	return TCL_ERROR;
    }
    if (TclIsVarUndefined(varPtr)) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"can't read \"%s\": no such variable",
		Tcl_GetString(nameObj)));
	Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "VARNAME",
		Tcl_GetString(nameObj), (char *) NULL);
	return TCL_ERROR;
    }
    if ((varPtr->flags & VAR_CONTRACT) && varPtr->value.objPtr != NULL
	    && TclAnnotInfo(varPtr->value.objPtr, NULL, &contract, NULL, NULL)
		== 1 && contract != NULL) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(contract->name, -1));
    } else {
	Tcl_ResetResult(interp);
    }
    return TCL_OK;
}

/* --------------------------------------------------------------------
 * Construction de la valeur d'un "set" annoté
 * -------------------------------------------------------------------- */

/* Contenu validé (objet neuf) de arg pour le type tp, ou NULL. */
Tcl_Obj *
TclTypedConform(Tcl_Interp *interp, TclType *tp, Tcl_Obj *arg)
{
    return TclTypedConformHint(interp, tp, arg, -1);
}

/* Idem, avec la variante désignée par un sélecteur S($champ) (ou -1). */
Tcl_Obj *
TclTypedConformHint(Tcl_Interp *interp, TclType *tp, Tcl_Obj *arg, int hint)
{
    int status, variant;
    TclType *at;
    Tcl_Obj *content, *copy;

    if (TclAnnotResolve(interp, arg, tp, &status, &at, &variant, &content)
	    != TCL_OK) {
	return NULL;
    }
    if (status == TCLA_RAW && at != NULL && at->kind == TCLT_SUM
	    && variant >= 0 && variant < at->nfields
	    && at->fields[variant].type != NULL
	    && at->fields[variant].type->kind == TCLT_SUM) {
	/* v18b : {/some}$t, t une valeur de la somme qu'est la charge : la
	 * charge garde sa variante (mesure/some/celsius) ; {/some/celsius}5,
	 * une chaîne d'étiquettes : la charge est un temp/celsius */
	TclType *ft = at->fields[variant].type, *vt = NULL;
	Tcl_Obj *top = NULL, *under, *pl, *r;
	TclType *rest = LabelRestType(interp, ft, arg);

	if (rest == NULL) {
	    return NULL;
	}
	if (rest != ft) {
	    Tcl_Obj *p1 = TclTypedConform(interp, rest, content);

	    if (p1 == NULL) {
		return NULL;
	    }
	    /* rangée comme une valeur de S (de variante w) */
	    pl = AsRootValue(interp, rest, p1);
	    TclDiscard(p1);
	    r = TclNewAnnotated(interp, at, variant, pl);
	    TclDiscard(pl);
	    return r;
	}
	under = TclAnnotPopTop(arg, &top);
	if (under != NULL && TclAnnotInfo(under, NULL, &vt, NULL, NULL) == 1
		&& vt != NULL && TclTypeSumRoot(vt) == TclTypeSumRoot(ft)) {
	    Tcl_IncrRefCount(under);
	    pl = TclTypedConform(interp, ft, under);
	    Tcl_DecrRefCount(under);
	    if (pl == NULL) {
		return NULL;
	    }
	    r = TclNewAnnotated(interp, at, variant, pl);
	    TclDiscard(pl);
	    return r;
	}
	if (under != NULL) {
	    TclDiscard(under);
	}
    }
    if (status == TCLA_RAW && !(variant >= 0 && TclSumTagged(at))
	    && !((TclTypeIsExpr(at) || TclTypeIsWords(at) || TclTypeIsVerb(at)
		    || (at->kind == TCLT_SUM && variant >= 0
		    && variant < at->nfields
		    && (TclTypeIsExpr(at->fields[variant].type)
		    || TclTypeIsWords(at->fields[variant].type))))
		&& !TclIsAnnotated(content))
	    && TclTypeValidate(interp, at, content, variant, NULL) != TCL_OK) {
	return NULL;
    }
    if ((status == TCLA_RAW || status == TCLA_TYPED)
	    && TclTypeIntToDoubleCheck(interp, tp, at, content) != TCL_OK) {
	return NULL;			/* v17z : int -> double, exact */
    }
    if ((status == TCLA_TYPED || status == TCLA_RAW) && tp->pred != NULL
	    && tp->predBase != NULL && !TclTypeEnters(tp, at)
	    && TclTypeEnters(tp->predBase, at)) {
	/* v17u : un T entre dans T((prédicat)) sans cast : le prédicat est
	 * vérifié (le visa) */
	if (TclTypeValidate(interp, tp, content, -1, NULL) != TCL_OK) {
	    return NULL;
	}
	at = tp;
    }
    if ((status == TCLA_TYPED || status == TCLA_RAW)
	    && tp->kind == TCLT_LIST && at->kind == TCLT_LIST
	    && tp->elem != NULL && at->elem != NULL && tp->elem->pred != NULL
	    && tp->elem->predBase != NULL && !TclTypeEnters(tp, at)
	    && TclTypeEnters(tp->elem->predBase, at->elem)) {
	/* v17u : list.T entre dans list.T((prédicat)), chaque élément
	 * vérifié (la longueur aussi, par la validation de la liste) */
	if (TclTypeValidate(interp, tp, content, -1, NULL) != TCL_OK) {
	    return NULL;
	}
	at = tp;
    }
    if ((status == TCLA_TYPED || status == TCLA_RAW)
	    && !TclTypeEnters(tp, at)
	    && !TclTypeIsPlainString(tp) && !TclTypeIsAny(tp)) {
	if (status == TCLA_TYPED) {	/* v17d : variante, règle */
	    Tcl_Obj *r = ImplicitTo(interp, tp, at, arg), *c;

	    if (r == NULL) {
		return NULL;
	    }
	    Tcl_IncrRefCount(r);
	    c = TclTypedConformHint(interp, tp, r, hint);
	    Tcl_DecrRefCount(r);
	    return c;
	}
	Mismatch(interp, tp, at);
	return NULL;
    }
    if (status == TCLA_TYPED && tp->binLink != NULL
	    && tp->binLink->ref != NULL && at == tp->binLink->ref) {
	/* L'adresse d'un lien de frontière garde son annotation. */
	return Tcl_DuplicateObj(arg);
    }
    if (TclTypeIsAny(tp)) {
	/* v17e : any, un méta-type : la valeur telle quelle (type et notes
	 * gardés), si son état y est */
	Tcl_Obj *sv = NULL;

	if (TclAnnotSettle(interp, arg, NULL, 0, &sv) != TCL_OK) {
	    return NULL;
	}
	Tcl_IncrRefCount(sv);
	if (TclTypeMetaCheck(interp, tp, sv) != TCL_OK) {
	    Tcl_DecrRefCount(sv);
	    return NULL;
	}
	copy = Tcl_DuplicateObj(sv);
	Tcl_DecrRefCount(sv);
	return copy;
    }
    copy = Tcl_DuplicateObj(content);
    /* Balise explicite d'une somme ({tEXt}...) : elle fixe la variante. */
    {
	int chosen = -1, trust = (status == TCLA_TYPED && at == tp), rcc;

	/* v17u : déjà de ce type, la valeur a son visa : ses prédicats ne
	 * sont pas revérifiés */
	if (trust) {
	    TclTypePredTrust(1);
	}
	rcc = (status == TCLA_TYPED ? TclTypeComplete : TclTypeCompleteBare)
		(interp, tp, copy,
		((status == TCLA_RAW || (status == TCLA_TYPED
			&& !TclSumTagged(tp)))
			&& (at == tp || (at != NULL && at->variantOf == tp))
			&& tp->kind == TCLT_SUM && variant >= 0) ? variant : hint,
		&chosen);
	if (trust) {
	    TclTypePredTrust(-1);
	}
	if (rcc != TCL_OK) {
	    TclDiscard(copy);
	    return NULL;
	}
	if (tp->kind == TCLT_SUM && hint < 0
		&& (TclTypeSumNeedsTag(tp, copy, chosen)
		|| (chosen >= 0 && TclIsAnnotated(copy)))) {
	    /* (v18b : ou une charge qui est une valeur d'une somme, avec sa
	     * variante : mesure/some/celsius) */
	    /*
	     * Partie d'une liste ou d'un produit : le contenu seul ne dit pas
	     * la variante (plusieurs variantes également strictes, ou une
	     * balise qui choisit une variante moins stricte) ; l'élément
	     * garde son annotation, que la validation relit.
	     */
	    Tcl_Obj *w = TclNewAnnotated(interp, tp, chosen, copy);

	    TclDiscard(copy);
	    return w;
	}
    }
    return copy;
}

static void
WrongArgs(Tcl_Interp *interp, const char *what)
{
    Tcl_SetObjResult(interp, Tcl_ObjPrintf("wrong # args: %s", what));
    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
}

/*
 * Règle de dépliage (§9) : un argument sans annotation est un élément ;
 * un argument annoté d'une collection du même genre que la cible, et dont
 * le type n'est pas déjà celui d'un élément attendu, est déplié.
 */
static int
BuildList(Tcl_Interp *interp, TclType *tp, Tcl_Size n, Tcl_Obj *const a[],
	Tcl_Obj **contentPtr)
{
    TclObjVec vec = {NULL, 0, 0};
    Tcl_Size i, j, m;
    Tcl_Obj **e, *content, *c, *e0;
    TclType *at;
    int status, variant, rc = TCL_ERROR;

    for (i = 0; i < n; i++) {
	if (TclAnnotResolve(interp, a[i], tp->elem, &status, &at, &variant,
		&content) != TCL_OK) {
	    goto done;
	}
	if (TclTypeIsAny(tp->elem)
		&& !((status == TCLA_TYPED || status == TCLA_RAW)
		&& at->kind == TCLT_LIST && strcmp(tp->name, "list") == 0)) {
	    /* list.any : l'élément garde son annotation, sans dépliage.
	     * (6 décembre : {list} sans paramètre est list<any>, mais une
	     * liste typée reçue s'y déplie, comme avant.) */
	    if (TclTypeMetaMask(tp->elem) != TCL_META_ANY) {
		/* v17e : list.typed, list.bare... : l'élément tel quel, son
		 * état vérifié */
		Tcl_Obj *one = TclTypedConform(interp, tp->elem, a[i]);

		if (one == NULL) {
		    goto done;
		}
		TclVecAdd(&vec, one);
		continue;
	    }
	    if (status == TCLA_TYPED || status == TCLA_RAW) {
		if (status == TCLA_RAW
			&& TclTypeValidate(interp, at, content, variant, NULL)
				!= TCL_OK) {
		    goto done;
		}
		c = Tcl_DuplicateObj(content);
		e0 = TclNewAnnotated(interp, at, variant, c);
		TclDiscard(c);
		if (e0 == NULL) {
		    goto done;
		}
		TclVecAdd(&vec, TclAnnotCarryNotes(a[i], e0));
	    } else {
		/* v18h : {}$x retire le type ; des notes (données) restent */
		TclVecAdd(&vec, Tcl_DuplicateObj(
			status == TCLA_EMPTY && TclAnnotIsCleared(a[i])
			? content : a[i]));
	    }
	    continue;
	}
	if ((status == TCLA_TYPED || status == TCLA_RAW)
		&& at->kind == TCLT_LIST && at != tp->elem) {
	    if (tp->nominal && at != tp && !TclTypeEnters(tp, at)) {
		/* v17d : list.point n'entre pas dans polygone (type def
		 * polygone list.point) : base -> nominal, un cast écrit,
		 * comme double -> Celsius ({polygone}$L) */
		Mismatch(interp, tp, at);
		goto done;
	    }
	    if (status == TCLA_RAW
		    && TclTypeValidate(interp, at, content, -1, NULL)
			    != TCL_OK) {
		goto done;
	    }
	    if (status == TCLA_TYPED && at->elem != NULL
		    && (tp->elem->kind == TCLT_INT || tp->elem->kind == TCLT_DOUBLE)
		    && at->elem->kind == tp->elem->kind
		    && !TclTypeAssignable(tp->elem, at->elem)
		    && !(tp->elem->pred != NULL && tp->elem->predBase != NULL
			&& TclTypeAssignable(tp->elem->predBase, at->elem))) {
		/* Pas de rétrécissement caché : list<int> n'entre pas dans
		 * list.int(u,8), comme int n'entre pas dans int(u,8). */
		Mismatch(interp, tp, at);
		goto done;
	    }
	    if (Tcl_ListObjGetElements(interp, content, &m, &e) != TCL_OK) {
		goto done;
	    }
	    for (j = 0; j < m; j++) {
		c = Tcl_DuplicateObj(e[j]);
		if (TclTypeValidate(interp, tp->elem, c, -1, NULL) != TCL_OK
			|| TclTypeIntToDoubleCheck(interp, tp->elem, at->elem,
			c) != TCL_OK) {
		    TclDiscard(c);
		    goto done;
		}
		TclVecAdd(&vec, TclAnnotCarryNotes(e[j], c));
	    }
	} else {
	    c = TclTypedConform(interp, tp->elem, a[i]);
	    if (c == NULL) {
		goto done;
	    }
	    if (status == TCLA_RAW && at == tp->elem && variant >= 0
		    && tp->elem->kind == TCLT_SUM && !TclIsAnnotated(c)) {
		/* {i}5 dans une liste de sommes : la balise est conservée. */
		Tcl_Obj *w = TclNewAnnotated(interp, tp->elem, variant, c);

		TclDiscard(c);
		c = w;
	    }
	    /* v17a : l'élément garde ses notes */
	    TclVecAdd(&vec, TclAnnotCarryNotes(a[i], c));
	}
    }
    *contentPtr = Tcl_NewListObj(vec.n, vec.v);
    rc = TCL_OK;

  done:
    TclVecFree(&vec);
    return rc;
}

/*
 * Champ idx d'un produit, de type S($champ) : si l'argument désigne lui-même
 * une variante (balise explicite {1}v, ou valeur typée d'une variante), elle
 * doit être celle que nomme le sélecteur. Sinon : erreur, au lieu d'une
 * relecture silencieuse dans l'autre variante.
 */
int
TclTypeTagCheck(Tcl_Interp *interp, const TclType *prod, Tcl_Size idx,
	Tcl_Obj *arg, Tcl_Obj *const *vals, Tcl_Size nvals)
{
    int hint = TclTypeTagVariantFrom(prod, idx, vals, nvals), status;
    int own = -1, variant = -1;
    TclType *ft, *at = NULL;
    Tcl_Obj *content;
    Tcl_Size v, j;

    if (hint < 0) {
	return TCL_OK;
    }
    ft = prod->fields[idx].type;
    {
	/* Une annotation qu'on ne sait pas résoudre ici n'est pas notre
	 * affaire : la construction normale dira ce qui ne va pas. */
	Tcl_Obj *saved = Tcl_GetObjResult(interp);
	int rc;

	Tcl_IncrRefCount(saved);
	rc = TclAnnotResolve(interp, arg, ft, &status, &at, &variant,
		&content);
	Tcl_SetObjResult(interp, saved);
	Tcl_DecrRefCount(saved);
	if (rc != TCL_OK) {
	    return TCL_OK;
	}
    }
    if ((status != TCLA_TYPED && status != TCLA_RAW) || at == NULL) {
	return TCL_OK;
    }
    if (at == ft) {
	own = variant;
    } else {
	for (v = 0; v < ft->nfields; v++) {
	    if (ft->fields[v].type == at) {
		own = (int) v;
		break;
	    }
	}
    }
    if (own < 0 || own == hint) {
	return TCL_OK;
    }
    j = TclTypeFieldIndex(prod, ft->binTag);
    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
	    "selector %s is %s but field %s of %s holds variant %s of %s",
	    ft->binTag, Tcl_GetString(TCL_ANNOT_CONTENT(vals[j])),
	    Tcl_GetString(prod->fields[idx].name), prod->name,
	    Tcl_GetString(ft->fields[own].name), ft->name));
    Tcl_SetErrorCode(interp, "TCL", "TYPE", "SELECTOR", (char *) NULL);
    return TCL_ERROR;
}

static int
BuildDict(Tcl_Interp *interp, TclType *tp, Tcl_Size n, Tcl_Obj *const a[],
	Tcl_Obj **contentPtr)
{
    Tcl_Obj *dict = Tcl_NewDictObj(), *content, *k, *v;
    Tcl_Size i = 0;
    TclType *at;
    int status, variant;

    while (i < n) {
	if (TclAnnotResolve(interp, a[i], NULL, &status, &at, &variant,
		&content) != TCL_OK) {
	    goto fail;
	}
	if ((status == TCLA_TYPED || status == TCLA_RAW)
		&& at->kind == TCLT_DICT && tp->nominal && at != tp
		&& !TclTypeEnters(tp, at)) {
	    Mismatch(interp, tp, at);	/* v17d : base -> nominal */
	    goto fail;
	}
	if ((status == TCLA_TYPED || status == TCLA_RAW)
		&& at->kind == TCLT_DICT) {
	    Tcl_DictSearch search;
	    Tcl_Obj *dk, *dv;
	    int done;

	    if (status == TCLA_RAW
		    && TclTypeValidate(interp, at, content, -1, NULL)
			    != TCL_OK) {
		goto fail;
	    }
	    if (Tcl_DictObjFirst(interp, content, &search, &dk, &dv, &done)
		    != TCL_OK) {
		goto fail;
	    }
	    for (; !done; Tcl_DictObjNext(&search, &dk, &dv, &done)) {
		Tcl_Obj *kc = Tcl_DuplicateObj(dk), *vc = Tcl_DuplicateObj(dv);

		if (TclTypeValidate(interp, tp->key, kc, -1, NULL) != TCL_OK
			|| TclTypeValidate(interp, tp->elem, vc, -1, NULL)
				!= TCL_OK) {
		    TclDiscard(kc);
		    TclDiscard(vc);
		    Tcl_DictObjDone(&search);
		    goto fail;
		}
		Tcl_DictObjPut(interp, dict, kc, vc);
		TclDiscard(kc);		/* clé en double : non gardée */
	    }
	    Tcl_DictObjDone(&search);
	    i++;
	    continue;
	}
	if (i + 1 >= n) {
	    WrongArgs(interp, "a dict needs an even number of elements");
	    goto fail;
	}
	k = TclTypedConform(interp, tp->key, a[i]);
	if (k == NULL) {
	    goto fail;
	}
	v = TclTypedConform(interp, tp->elem, a[i + 1]);
	if (v == NULL) {
	    TclDiscard(k);
	    goto fail;
	}
	Tcl_DictObjPut(interp, dict, k, TclAnnotCarryNotes(a[i + 1], v));	/* v17a : notes gardées */
	TclDiscard(k);			/* clé en double : non gardée */
	i += 2;
    }
    *contentPtr = dict;
    return TCL_OK;

  fail:
    TclDiscard(dict);
    return TCL_ERROR;
}

/*
 * Deux lectures possibles pour n == nf arguments (n pair) : positionnelle
 * (une valeur par champ) ou nom/valeur (n/2 couples, champs omis par
 * défaut). On essaie les deux SANS rien modifier ni laisser de message :
 * si une seule est valide on la choisit ; si les deux le sont, c'est une
 * ambiguïté réelle ; si aucune, on garde la lecture positionnelle (son
 * message d'erreur est celui d'avant).
 */
/*
 * {T.champ}valeur : un seul champ d'un produit, les autres prenant leur
 * défaut -- même écriture que {Val.i}5 pour la variante d'une somme.
 * Rend 1 (idx et *valuePtr remplis), 0 (ce n'est pas cette écriture) ou -1
 * (T.champ désigne un champ inexistant de T : message dans l'interp).
 */
/*
 * {aut.nom}x dans un constructeur de paire : "aut.nom" désigne le champ d'un
 * AUTRE produit. Rend 1 avec un message dédié dans l'interp, 0 sinon.
 */
static int
ForeignFieldTag(Tcl_Interp *interp, TclType *tp, const char *text,
	Tcl_Size len)
{
    const char *dot = NULL, *p;
    TclType *other;
    Tcl_InterpState st;

    for (p = text; p < text + len; p++) {
	if (*p == '/') {
	    dot = p;
	}
    }
    if (dot == NULL || dot == text || dot + 1 >= text + len) {
	return 0;
    }
    st = Tcl_SaveInterpState(interp, TCL_OK);
    other = TclTypeParse(interp, text, dot - text);
    (void) Tcl_RestoreInterpState(interp, st);
    if (other == NULL || other == tp || other->kind != TCLT_PRODUCT) {
	return 0;
    }
    TclAnnotLegacyQualifiedError(interp, text, len, dot - text);
    return 1;			/* 6 décembre : {P/f} retirée */
}

static int
ProductFieldTag(Tcl_Interp *interp, TclType *tp, Tcl_Obj *arg,
	Tcl_Obj **valuePtr, Tcl_Size *idxPtr)
{
    Tcl_Obj *content, *raw = NULL;
    const char *text, *dot, *p;
    Tcl_Size len;
    TclType *named;

    if (TclAnnotInfo(arg, &content, NULL, NULL, &raw) != 2 || raw == NULL) {
	return 0;
    }
    text = Tcl_GetStringFromObj(raw, &len);
    dot = NULL;
    for (p = text; p < text + len; p++) {
	if (*p == '/') {
	    dot = p;			/* dernier point : le nom du champ */
	}
    }
    if (dot == NULL || dot == text || dot + 1 >= text + len) {
	return 0;
    }
    if ((Tcl_Size) strlen(tp->name) == dot - text
	    && memcmp(text, tp->name, dot - text) == 0) {
	named = tp;
    } else {
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	named = TclTypeParse(interp, text, dot - text);
	(void) Tcl_RestoreInterpState(interp, st);
    }
    if (named != tp) {
	return ForeignFieldTag(interp, tp, text, len) ? -1 : 0;
    }
    /* 6 décembre : {P/f} retirée ; {/f} nomme le champ */
    (void) valuePtr;
    (void) idxPtr;
    (void) content;
    TclAnnotLegacyQualifiedError(interp, text, len, dot - text);
    return -1;
}

/*
 * CheckDynCounts --
 *
 *	Un champ liste dont le nombre d'éléments est une expression sur d'autres
 *	champs (list($n).T) porte une contrainte entre champs : la valeur du
 *	produit doit la respecter dès sa construction, sans attendre l'encodage
 *	binaire. L'expression est évaluée avec les valeurs des champs
 *	qu'elle cite ($n...). Les affectations ultérieures champ par champ ne sont
 *	pas contrôlées (un état intermédiaire est légitime) : type binary vérifie
 *	à nouveau à l'écriture.
 *
 *	A list field whose element count is an expression over other fields
 *	(list($n).T) carries a constraint between fields: the product value must
 *	satisfy it as soon as it is built, without waiting for the binary
 *	encoding. Later field-by-field assignments are not checked (an intermediate
 *	state is legitimate); type binary checks again when writing.
 */

static int
CheckDynCounts(Tcl_Interp *interp, TclType *tp, Tcl_Obj **slot)
{
    Tcl_Size i, j, k, len, nn;
    Tcl_Obj *params, *lambda, *call[10], *refs[8];
    Tcl_WideInt want;
    const char *e, *q;
    char buf[128];

    for (i = 0; i < tp->nfields; i++) {
	TclType *ft = tp->fields[i].type;
	int ok = 1;

	if (ft->kind != TCLT_LIST || ft->binDyn == NULL
		|| ft->binDyn->kind != TCLDYN_EXPR || ft->binDyn->expr == NULL
		|| slot[i] == NULL) {
	    continue;
	}

	/* Les champs cités ($nom) : paramètres d'un apply, valeurs = champs. */
	nn = 0;
	params = Tcl_NewListObj(0, NULL);
	Tcl_IncrRefCount(params);
	for (e = ft->binDyn->expr; *e != '\0' && ok; e++) {
	    Tcl_Size nl, fi;

	    if (*e != '$') {
		continue;
	    }
	    for (q = e + 1; *q != '\0' && (isalnum(UCHAR(*q)) || *q == '_'); q++) {
		/* vide */
	    }
	    nl = q - e - 1;
	    if (nl <= 0 || nl >= (Tcl_Size) sizeof(buf)) {
		continue;
	    }
	    memcpy(buf, e + 1, nl);
	    buf[nl] = '\0';
	    e = q - 1;
	    fi = TclTypeFieldIndex(tp, buf);
	    if (fi < 0 || slot[fi] == NULL) {
		ok = 0;			/* pas un champ de ce produit */
		break;
	    }
	    for (k = 0; k < nn; k++) {
		Tcl_Obj *nm;

		Tcl_ListObjIndex(NULL, params, k, &nm);
		if (strcmp(Tcl_GetString(nm), buf) == 0) {
		    break;
		}
	    }
	    if (k < nn) {
		continue;
	    }
	    if (nn >= 8) {
		ok = 0;
		break;
	    }
	    Tcl_ListObjAppendElement(NULL, params, Tcl_NewStringObj(buf, nl));
	    refs[nn++] = slot[fi];
	}
	if (!ok || nn == 0) {
	    Tcl_DecrRefCount(params);
	    continue;			/* non contrôlable ici */
	}

	lambda = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, lambda, params);
	Tcl_ListObjAppendElement(NULL, lambda,
		Tcl_ObjPrintf("expr {%s}", ft->binDyn->expr));
	Tcl_DecrRefCount(params);
	call[0] = Tcl_NewStringObj("apply", -1);
	call[1] = lambda;
	for (j = 0; j < nn; j++) {
	    /* valeur nue : sans l'annotation du champ */
	    call[2 + j] = Tcl_NewStringObj(Tcl_GetString(refs[j]), -1);
	}
	len = 2 + nn;
	for (j = 0; j < len; j++) {
	    Tcl_IncrRefCount(call[j]);
	}
	k = Tcl_EvalObjv(interp, len, call, 0);
	for (j = 0; j < len; j++) {
	    Tcl_DecrRefCount(call[j]);
	}
	if (k != TCL_OK || Tcl_GetWideIntFromObj(NULL,
		Tcl_GetObjResult(interp), &want) != TCL_OK) {
	    Tcl_ResetResult(interp);	/* type binary jugera à l'écriture */
	    continue;
	}
	Tcl_ResetResult(interp);
	if (Tcl_ListObjLength(NULL, slot[i], &len) == TCL_OK
		&& (Tcl_WideInt) len != want) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "field \"%s\" of %s holds %" TCL_SIZE_MODIFIER "d "
		    "elements, but its size says %" TCL_LL_MODIFIER "d (%s)",
		    Tcl_GetString(tp->fields[i].name), tp->name, len,
		    (Tcl_WideInt) want, ft->binDyn->expr));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "FIELD", "SIZE",
		    (char *) NULL);
	    return TCL_ERROR;
	}
    }
    return TCL_OK;
}

static int
BuildProductEx(Tcl_Interp *interp, TclType *tp, Tcl_Size n,
	Tcl_Obj *const a[], Tcl_Obj **contentPtr, int named)
{
    Tcl_Size nf = tp->nfields, i, idx;
    Tcl_Obj **slot, *content;
    TclType *at;
    int status, variant, rc = TCL_ERROR, forceNameValue = named;
    Tcl_Obj *tagArgs[2] = {NULL, NULL};

    slot = (Tcl_Obj **) Tcl_Alloc((nf ? nf : 1) * sizeof(Tcl_Obj *));
    memset(slot, 0, (nf ? nf : 1) * sizeof(Tcl_Obj *));

    if (named) {
	goto nameValue;
    }
    if (n == 1 && TclAnnotResolve(interp, a[0], NULL, &status, &at, &variant,
	    &content) == TCL_OK && status == TCLA_TYPED && at == tp) {
	*contentPtr = Tcl_DuplicateObj(content);	/* copie d'un produit */
	rc = TCL_OK;
	goto done;
    }
    if (n == 1 && tp->kind == TCLT_PRODUCT) {
	Tcl_Size fidx;
	Tcl_Obj *fval;
	int ft = ProductFieldTag(interp, tp, a[0], &fval, &fidx);

	if (ft < 0) {
	    goto done;
	}
	if (ft > 0) {
	    /* {T.champ}valeur : lu comme "champ valeur", le reste par défaut. */
	    tagArgs[0] = Tcl_NewStringObj(Tcl_GetString(tp->fields[fidx].name),
		    TCL_AUTO_LENGTH);
	    tagArgs[1] = fval;
	    Tcl_IncrRefCount(tagArgs[0]);
	    a = tagArgs;
	    n = 2;
	    forceNameValue = 1;
	}
    }
    if (n == 1 && nf > 1 && !forceNameValue && tp->kind == TCLT_PRODUCT) {
	/*
	 * v17d : un seul argument pour un produit de plusieurs champs : la
	 * valeur entière (lecture native, règle depuis une valeur nue, règle
	 * depuis un autre type), comme type cast et un argument typé.
	 */
	*contentPtr = TclTypedConform(interp, tp, a[0]);
	rc = (*contentPtr != NULL) ? TCL_OK : TCL_ERROR;
	goto done;
    }
    if (n == nf && !forceNameValue) {
	for (i = 0; i < nf; i++) {
	    if (TclTypeTagCheck(interp, tp, i, a[i], a, n) != TCL_OK) {
		goto done;
	    }
	    slot[i] = TclTypedConformHint(interp, tp->fields[i].type, a[i],
		    TclTypeTagVariantFrom(tp, i, a, n));
	    if (slot[i] == NULL) {
		goto done;
	    }
	    slot[i] = TclAnnotCarryData(a[i], slot[i]);	/* v18k */
	}
    } else if (forceNameValue || n == 0) {
      nameValue:
	/*
	 * Forme nom/valeur, éventuellement PARTIELLE : les champs omis
	 * prennent leur valeur par défaut ("=" dans la définition du type).
	 * Aucun argument : tous les champs sont par défaut.
	 */

	{
	    /* Deux passes : un champ S($champ) attend que son sélecteur soit
	     * connu (il peut être donné après lui). */
	  int pass;
	  for (pass = 0; pass < 2; pass++) {
	for (i = 0; i < n / 2; i++) {
	    idx = TclTypeFieldIndex(tp, Tcl_GetString(a[2 * i]));
	    if (idx >= 0 && idx < nf) {
		TclType *fty = tp->fields[idx].type;
		int tagged = (fty != NULL && fty->kind == TCLT_SUM
			&& fty->binTag != NULL && fty->binTag[0] != '=');

		if (tagged != pass) {
		    continue;
		}
	    } else if (pass == 1) {
		continue;
	    }
	    if (idx < 0 || slot[idx] != NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"%s field \"%s\" in %s", idx < 0 ? "unknown"
			: "duplicate", Tcl_GetString(a[2 * i]), tp->name));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "FIELD", (char *) NULL);
		goto done;
	    }
	    if (TclTypeTagCheck(interp, tp, idx, a[2 * i + 1], slot, nf)
		    != TCL_OK) {
		goto done;
	    }
	    slot[idx] = TclTypedConformHint(interp, tp->fields[idx].type,
		    a[2 * i + 1], TclTypeTagVariantFrom(tp, idx, slot, nf));
	    if (slot[idx] == NULL) {
		goto done;
	    }
	    slot[idx] = TclAnnotCarryData(a[2 * i + 1], slot[idx]);	/* v18k */
	}
	  }
	}
	for (i = 0; i < nf; i++) {
	    if (slot[i] != NULL) {
		continue;
	    }
	    if (tp->fields[i].defcmd != NULL) {
		/* défaut calculé : [script] tourne à chaque construction */
		char what[200];
		Tcl_Obj *res = NULL;

		snprintf(what, sizeof(what), "field \"%s\" of %s",
			Tcl_GetString(tp->fields[i].name), tp->name);
		if (TclTypeRunDefault(interp, what, tp->fields[i].defcmd, &res)
			!= TCL_OK) {
		    goto done;
		}
		Tcl_IncrRefCount(res);
		slot[i] = TclTypedConform(interp, tp->fields[i].type, res);
		Tcl_DecrRefCount(res);
		if (slot[i] == NULL) {
		    goto done;
		}
		continue;
	    }
	    if (tp->fields[i].defval == NULL && tp->fields[i].type != NULL
		    && tp->fields[i].type->kind == TCLT_SUM
		    && tp->fields[i].type->nfields == 1
		    && tp->fields[i].type->fields[0].type == NULL
		    && tp->fields[i].type->fields[0].literal != NULL) {
		/* 13 décembre : un champ de type constant {"n"}k prend sa
		 * seule valeur */
		slot[i] = TclTypedConform(interp, tp->fields[i].type,
			tp->fields[i].type->fields[0].literal);
		if (slot[i] == NULL) {
		    goto done;
		}
		continue;
	    }
	    if (tp->fields[i].defval == NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"field \"%s\" of %s has no value and no default",
			Tcl_GetString(tp->fields[i].name), tp->name));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "FIELD", (char *) NULL);
		goto done;
	    }
	    slot[i] = TclTypedConform(interp, tp->fields[i].type,
		    tp->fields[i].defval);
	    if (slot[i] == NULL) {
		goto done;
	    }
	}
    } else {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"wrong # args: %s needs %" TCL_SIZE_MODIFIER "d values; to "
		"name fields (the others take their default), write "
		"{/field}value or set {%s}var(field,...) value...",
		tp->name, nf, tp->name));
	Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
	goto done;
    }
    if (CheckDynCounts(interp, tp, slot) != TCL_OK) {
	goto done;
    }
    *contentPtr = Tcl_NewListObj(nf, slot);
    memset(slot, 0, nf * sizeof(Tcl_Obj *));	/* la liste en est propriétaire */
    rc = TCL_OK;

  done:
    for (i = 0; i < nf; i++) {
	if (slot[i] != NULL) {
	    TclDiscard(slot[i]);
	}
    }
    Tcl_Free(slot);
    if (tagArgs[0] != NULL) {
	Tcl_DecrRefCount(tagArgs[0]);
    }
    return rc;
}

static int
BuildProduct(Tcl_Interp *interp, TclType *tp, Tcl_Size n, Tcl_Obj *const a[],
	Tcl_Obj **contentPtr)
{
    return BuildProductEx(interp, tp, n, a, contentPtr, 0);
}

/* Nom/valeur imposé (constructeur par chemin) : jamais positionnel. */
int
TclBuildProductNamed(Tcl_Interp *interp, TclType *tp, Tcl_Size n,
	Tcl_Obj *const a[], Tcl_Obj **contentPtr)
{
    return BuildProductEx(interp, tp, n, a, contentPtr, 1);
}

static int
BuildSum(Tcl_Interp *interp, TclType *tp, int forced, Tcl_Size n,
	Tcl_Obj *const a[], Tcl_Obj **contentPtr, int *variantPtr)
{
    int status, variant;
    TclType *at;
    Tcl_Obj *content, *c;
    Tcl_Size i;

    if (TclTypeIsVerb(tp) && n == 1) {
	/* 13 décembre : un verbe : l'espèce constatée est la variante ; une
	 * variante écrite ({verb/coroutine}, {/coroutine}) est vérifiée */
	TclType *vt = NULL;
	int sp = forced;

	if (TclAnnotInfo(a[0], NULL, &vt, NULL, NULL) == 1 && vt != NULL
		&& TclTypeIsVerb(vt)) {
	    Tcl_Obj *r = TclTypedConform(interp, tp, a[0]);

	    if (r == NULL) {
		return TCL_ERROR;
	    }
	    Tcl_IncrRefCount(r);
	    *contentPtr = Tcl_DuplicateObj(TCL_ANNOT_CONTENT(r));
	    (void) TclAnnotInfo(r, NULL, NULL, variantPtr, NULL);
	    Tcl_DecrRefCount(r);
	    return TCL_OK;
	}
	if (TclAnnotResolve(interp, a[0], tp, &status, &at, &variant,
		&content) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (status == TCLA_RAW && variant >= 0) {
	    sp = variant;
	}
	c = Tcl_DuplicateObj(content);
	if (TclVerbNormalize(interp, tp, c, &sp) != TCL_OK) {
	    TclDiscard(c);
	    return TCL_ERROR;
	}
	*contentPtr = c;
	*variantPtr = sp;
	return TCL_OK;
    }
    if (TclSumTagged(tp) && n == 2 && forced < 0) {
	/* v16w : set {S}x v charge : la variante, puis sa valeur */
	Tcl_Obj *pair[2];
	Tcl_Size vi = TclTypeFieldIndex(tp, Tcl_GetString(a[0]));

	if (vi < 0 || tp->fields[vi].type == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("%s has no variant \"%s\" "
		    "with a value", tp->name, Tcl_GetString(a[0])));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "VARIANT", (char *) NULL);
	    return TCL_ERROR;
	}
	c = TclTypedConform(interp, tp->fields[vi].type, a[1]);
	if (c == NULL) {
	    return TCL_ERROR;
	}
	pair[0] = tp->fields[vi].name;
	pair[1] = c;
	*contentPtr = Tcl_NewListObj(2, pair);
	*variantPtr = (int) vi;
	return TCL_OK;
    }
    if (n != 1 && !(tp->sumMode == TCLT_SUM_UNION && n > 1 && forced < 0)) {
	WrongArgs(interp, TclSumTagged(tp) ? "a sum value takes one "
		"argument, or two: the variant then its value"
		: "a sum value takes exactly one argument");
	return TCL_ERROR;
    }
    if (n > 1) {
	/* v16w : set {U}u 3 4 : une union reçoit la liste des valeurs */
	c = Tcl_NewListObj(n, a);
	if (TclTypeValidate(interp, tp, c, -1, variantPtr) != TCL_OK) {
	    TclDiscard(c);
	    return TCL_ERROR;
	}
	*contentPtr = c;
	return TCL_OK;
    }
    if (forced >= 0) {			/* set {U}x(d) 5 */
	TclType *at0 = NULL;

	if (TclAnnotInfo(a[0], NULL, &at0, NULL, NULL) == 1 && at0 != NULL
		&& TclTypeSumRoot(at0) == TclTypeSumRoot(tp)) {
	    /* v18b : set {S/v}x $s, s une valeur de S : la valeur entière
	     * (sa variante doit être v, sa charge garde la sienne) */
	    Tcl_Obj *r = TclTypedConform(interp, tp, a[0]);

	    if (r == NULL) {
		return TCL_ERROR;
	    }
	    Tcl_IncrRefCount(r);
	    *contentPtr = Tcl_DuplicateObj(TCL_ANNOT_CONTENT(r));
	    Tcl_DecrRefCount(r);
	    *variantPtr = forced;
	    return TCL_OK;
	}
	if (tp->fields[forced].type == NULL) {
	    c = Tcl_DuplicateObj(tp->fields[forced].literal);
	} else {
	    c = TclTypedConform(interp, tp->fields[forced].type, a[0]);
	}
	if (c == NULL) {
	    return TCL_ERROR;
	}
	if (TclSumTagged(tp)) {
	    Tcl_Obj *w = TclSumMake(tp, forced, c);

	    TclDiscard(c);
	    c = w;
	}
	*contentPtr = c;
	*variantPtr = forced;
	return TCL_OK;
    }
    if (TclAnnotResolve(interp, a[0], tp, &status, &at, &variant, &content)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    c = Tcl_DuplicateObj(content);
    if (status == TCLA_RAW && variant >= 0 && TclSumLabeled(tp)) {
	/* set {S}x {d:}5 : l'étiquette donne la variante, la valeur est sa
	 * charge, conformée à la variante (v16w ; v17z : la variante reste en
	 * métadonnée, la valeur est la charge seule) */
	Tcl_Obj *pl;

	if (tp->fields[variant].type == NULL) {
	    pl = NULL;
	} else {
	    TclType *ft = tp->fields[variant].type, *vt = NULL;
	    Tcl_Obj *top = NULL, *under = NULL;
	    TclType *rest = LabelRestType(interp, ft, a[0]);

	    if (rest == NULL) {
		TclDiscard(c);
		return TCL_ERROR;
	    }
	    if (rest != ft) {
		ft = rest;		/* v18b : {/some/celsius}5 */
	    } else if (ft->kind == TCLT_SUM) {
		/* v18b : {/some}$t, t une valeur de la somme qu'est la
		 * charge : sa variante est gardée (mesure/some/celsius) */
		under = TclAnnotPopTop(a[0], &top);
		if (under != NULL && (TclAnnotInfo(under, NULL, &vt, NULL, NULL)
			!= 1 || vt == NULL
			|| TclTypeSumRoot(vt) != TclTypeSumRoot(ft))) {
		    TclDiscard(under);
		    under = NULL;
		}
	    }
	    if (under != NULL) {
		Tcl_IncrRefCount(under);
		pl = TclTypedConform(interp, ft, under);
		Tcl_DecrRefCount(under);
	    } else {
		pl = TclTypedConform(interp, ft, c);
	    }
	    if (pl != NULL && ft != tp->fields[variant].type) {
		/* la charge, une valeur de S/w : rangée comme une valeur de
		 * S (de variante w), comme {/some}$t */
		Tcl_Obj *p2 = AsRootValue(interp, ft, pl);

		TclDiscard(pl);
		pl = p2;
	    }
	    if (pl == NULL) {
		TclDiscard(c);
		return TCL_ERROR;
	    }
	}
	TclDiscard(c);
	if (TclSumTagged(tp)) {
	    c = TclSumMake(tp, variant, pl);
	    if (pl != NULL) {
		TclDiscard(pl);
	    }
	} else {
	    c = (pl != NULL) ? pl
		    : Tcl_DuplicateObj(tp->fields[variant].literal);
	}
	*variantPtr = variant;
	*contentPtr = c;
	return TCL_OK;
    }
    if (status == TCLA_RAW && variant >= 0) {	/* set {U}x {d}5 */
	if (TclTypeValidate(interp, tp, c, variant, variantPtr) != TCL_OK) {
	    TclDiscard(c);
	    return TCL_ERROR;
	}
	*contentPtr = c;
	return TCL_OK;
    }
    if (status == TCLA_TYPED && (at == tp || (at->kind == TCLT_SUM
	    && (TclTypeAssignable(tp, at) || at->variantOf == tp)))) {
	/* copie d'une somme (v18b : ou d'une valeur de S/v) */
	*variantPtr = variant;
	*contentPtr = c;
	return TCL_OK;
    }
    if (status == TCLA_TYPED || status == TCLA_RAW) {
	if (status == TCLA_RAW
		&& TclTypeValidate(interp, at, c, -1, NULL) != TCL_OK) {
	    TclDiscard(c);
	    return TCL_ERROR;
	}
	{
	    int found = -1, again = -1;

	    for (i = 0; i < tp->nfields; i++) {
		if (tp->fields[i].type == at) {	/* du type d'une variante */
		    if (found < 0) {
			found = (int) i;
		    } else if (again < 0) {
			again = (int) i;
		    }
		}
	    }
	    if (found >= 0 && again >= 0 && TclSumStrict(tp)) {
		/* v16w : deux variantes de ce type : laquelle ? */
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("a value of type %s "
			"fits variants %s and %s of %s: write {/%s}value",
			at->name, Tcl_GetString(tp->fields[found].name),
			Tcl_GetString(tp->fields[again].name), tp->name,
			Tcl_GetString(tp->fields[found].name)));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "AMBIGUOUS",
			(char *) NULL);
		TclDiscard(c);
		return TCL_ERROR;
	    }
	    if (found >= 0) {
		*variantPtr = found;
		if (TclSumTagged(tp)) {
		    Tcl_Obj *w = TclSumMake(tp, found, c);

		    TclDiscard(c);
		    c = w;
		}
		*contentPtr = c;
		return TCL_OK;
	    }
	}
	TclDiscard(c);
	if (status == TCLA_TYPED) {	/* v17d : une règle déclarée */
	    Tcl_Obj *r = ImplicitTo(interp, tp, at, a[0]);
	    TclType *rt = NULL;

	    if (r == NULL) {
		return TCL_ERROR;
	    }
	    Tcl_IncrRefCount(r);
	    (void) TclAnnotInfo(r, &c, &rt, variantPtr, NULL);
	    c = Tcl_DuplicateObj(c);
	    Tcl_DecrRefCount(r);
	    *contentPtr = c;
	    return TCL_OK;
	}
	Mismatch(interp, tp, at);
	return TCL_ERROR;
    }
    if ((status == TCLA_PLAIN
	    ? TclTypeCompleteBare(interp, tp, c, -1, variantPtr)
	    : TclTypeValidate(interp, tp, c, -1, variantPtr)) != TCL_OK) {
	TclDiscard(c);
	return TCL_ERROR;
    }
    *contentPtr = c;
    return TCL_OK;
}

static int
BuildValue(Tcl_Interp *interp, TclType *tp, int forced, Tcl_Size n,
	Tcl_Obj *const a[], Tcl_Obj **contentPtr, int *variantPtr)
{
    *variantPtr = -1;
    switch (tp->kind) {
    case TCLT_INT:
    case TCLT_DOUBLE:
    case TCLT_STRING:
    case TCLT_VAR:
	if (n != 1) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "wrong # args: should be \"set {%s}varName value\"",
		    tp->name));
	    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
	    return TCL_ERROR;
	}
	*contentPtr = TclTypedConform(interp, tp, a[0]);
	return (*contentPtr != NULL) ? TCL_OK : TCL_ERROR;
    case TCLT_LIST:
	if (tp->reserved == TCLT_RESERVED_SCRIPT && n == 1
		&& !TclIsAnnotated(a[0])) {
	    /* 14 décembre : set {script}s TEXTE : le texte, lu en script
	     * (un mot seul n'est pas une commande isolée) */
	    *contentPtr = TclTypedConform(interp, tp, a[0]);
	    return (*contentPtr != NULL) ? TCL_OK : TCL_ERROR;
	}
	return BuildList(interp, tp, n, a, contentPtr);
    case TCLT_DICT:
	return BuildDict(interp, tp, n, a, contentPtr);
    case TCLT_PRODUCT:
	return BuildProduct(interp, tp, n, a, contentPtr);
    case TCLT_SUM:
	return BuildSum(interp, tp, forced, n, a, contentPtr, variantPtr);
    }
    return TCL_ERROR;
}

/*
 * 7 décembre : construire une valeur de collection de type tp à partir de
 * mots d'arguments, comme set {tp}x a b c : chaque mot lit son étiquette
 * dans le contexte de l'élément (args variadique d'une procédure typée).
 * *resultPtr : la valeur typée (compte 0).
 */
int
TclTypedBuildArgs(Tcl_Interp *interp, TclType *tp, Tcl_Size n,
	Tcl_Obj *const objv[], Tcl_Obj **resultPtr)
{
    Tcl_Obj **sa, *c = NULL;
    Tcl_Size i, k = 0;
    int variant = -1, rc = TCL_ERROR;
    const TclType *lt = (tp->kind == TCLT_LIST) ? tp : NULL;

    if (lt == NULL) {
	*resultPtr = NULL;
	return TCL_ERROR;
    }
    sa = (Tcl_Obj **) Tcl_Alloc((n > 0 ? n : 1) * sizeof(Tcl_Obj *));
    for (k = 0; k < n; k++) {
	Tcl_Obj *one;

	if (TclAnnotSettle(interp, objv[k], lt->elem, 0, &one) != TCL_OK) {
	    goto done;
	}
	Tcl_IncrRefCount(one);
	sa[k] = one;
    }
    if (BuildValue(interp, tp, 0, n, sa, &c, &variant) != TCL_OK) {
	goto done;
    }
    if (TclTypeComplete(interp, tp, c, -1, NULL) != TCL_OK) {
	TclDiscard(c);
	goto done;
    }
    *resultPtr = TclNewAnnotated(interp, tp, variant, c);
    TclDiscard(c);
    rc = TCL_OK;
  done:
    for (i = 0; i < k; i++) {
	Tcl_DecrRefCount(sa[i]);
    }
    Tcl_Free(sa);
    return rc;
}

/* --------------------------------------------------------------------
 * set {T}nom args...  (appelée par Tcl_SetObjCmd quand objv[1] est
 * une annotation)
 * -------------------------------------------------------------------- */

int
TclSetAnnotatedCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Tcl_Obj *nameObj, *baseObj = NULL, *c = NULL, *valueA = NULL;
    Tcl_Obj *res, **sa = NULL, *pend = NULL;
    TclType *tp;
    Tcl_Size nargs = objc - 2, i, np = 0;
    int status, avar, variant = -1, forced = -1, hadBit, rc = TCL_ERROR;
    const char *name;
    char *ctorPath = NULL;
    Tcl_Obj **tagVals = NULL, **tagNames = NULL;
    int fieldTags = 0;
    Var *varPtr, *arrayPtr = NULL;
    TclType *sumTp = NULL;		/* v16o : set {S/v}x {/f}a {/g}b */
    int sumVar = -1;

    for (i = 2; i < objc; i++) {
	if (TclAnnotCheckDataWord(interp, objv[i]) != TCL_OK) {
	    return TCL_ERROR;		/* set {T}x {~}v : une donnée */
	}
    }

    if (TclIsAnnotated(objv[1])) {
	/* 6 décembre : {T{ }notes}x : des notes sur un nom de variable n'ont
	 * pas de sens (le nom prend un type) */
	Tcl_Obj *all = TclAnnotPendingOfEx(objv[1], 0, 1);
	Tcl_Obj *pd = TclAnnotPending(objv[1]);
	Tcl_Size na = 0, npd = 0;

	Tcl_IncrRefCount(all);
	Tcl_IncrRefCount(pd);
	Tcl_ListObjLength(NULL, all, &na);
	Tcl_ListObjLength(NULL, pd, &npd);
	Tcl_DecrRefCount(all);
	Tcl_DecrRefCount(pd);
	if (na > npd) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj("notes cannot be "
		    "written on a variable name: a variable name takes a type",
		    -1));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "NAMENOTES", (char *) NULL);
	    return TCL_ERROR;
	}
    }
    if (TclAnnotResolve(interp, objv[1], NULL, &status, &tp, &avar, &nameObj)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    if (status != TCLA_EMPTY && tp == NULL) {
	/*
	 * Le nom d'une variable attend un TYPE : un nom inconnu n'y est pas
	 * une note, et une annotation locale ({-v}) n'y a pas de sens.
	 */
	Tcl_Obj *raw = NULL;
	Tcl_Size rl;
	const char *rt;

	TclAnnotInfo(objv[1], NULL, NULL, NULL, &raw);
	rt = (raw != NULL) ? Tcl_GetStringFromObj(raw, &rl) : "";
	if (raw == NULL) {
	    rl = 0;
	}
	if (TclTypeParse(interp, rt, rl) == NULL
		&& TclAnnotErrorCodeIs(interp, "BADCHAR")) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "local annotation {%s} cannot declare a variable: a "
		    "variable name takes a type", rt));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "LOCALANNOT",
		    (char *) NULL);
	} else if (Tcl_GetCharLength(Tcl_GetObjResult(interp)) == 0) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "unknown type \"%s\"", rt));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNKNOWN", (char *) NULL);
	}
	return TCL_ERROR;
    }
    name = Tcl_GetString(nameObj);

    /* Somme : set {U}x(d) 5 choisit la variante d comme un champ. */
    if (status == TCLA_RAW && tp->kind == TCLT_SUM) {
	size_t len = strlen(name);
	const char *open = strchr(name, '(');

	if (open != NULL && len > 0 && name[len - 1] == ')') {
	    char *tag = (char *) Tcl_Alloc(len);

	    memcpy(tag, open + 1, len - (open - name) - 2);
	    tag[len - (open - name) - 2] = '\0';
	    if (strpbrk(tag, ".,(") != NULL) {
		/* v16o : set {segment}s(lien.(cible,contenu)) ... : un chemin
		 * qui choisit la variante puis construit sa valeur. */
		ctorPath = tag;
		baseObj = Tcl_NewStringObj(name, open - name);
		goto pathChosen;
	    }
	    forced = (int) TclTypeFieldIndex(tp, tag);
	    Tcl_Free(tag);
	    if (forced < 0 || tp->fields[forced].type == NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"%s has no variant named in \"%s\"", tp->name, name));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "VARIANT", (char *) NULL);
		return TCL_ERROR;
	    }
	    baseObj = Tcl_NewStringObj(name, open - name);
	}
    }
    /* Produit, liste, dict : set {T}R(chemin) v... construit par les champs
     * nommés, les indices ou les clés. */
    if (baseObj == NULL && (status == TCLA_RAW || status == TCLA_TYPED)
	    && (tp->kind == TCLT_PRODUCT || tp->kind == TCLT_LIST
		|| tp->kind == TCLT_DICT)) {
	size_t len = strlen(name);
	const char *open = strchr(name, '(');

	if (open != NULL && open != name && len > 0 && name[len - 1] == ')') {
	    ctorPath = (char *) Tcl_Alloc(len);
	    memcpy(ctorPath, open + 1, len - (open - name) - 2);
	    ctorPath[len - (open - name) - 2] = '\0';
	    baseObj = Tcl_NewStringObj(name, open - name);
	}
    }
  pathChosen:
    if (forced < 0 && status == TCLA_RAW && tp->kind == TCLT_SUM && avar >= 0
	    && ctorPath == NULL) {
	forced = avar;			/* set {Val.s}x 7 */
    }
    /*
     * 17 décembre : set {S}x {/v/f}a {/v/g}b : chaque étiquette nomme la
     * variante v (un produit) puis son champ, comme {/some/celsius} nomme
     * une variante de la charge. Même chose que set {S/v}x {/f}a {/g}b. Sans
     * cela, les étiquettes restaient dans les champs.
     */
    if (forced < 0 && ctorPath == NULL && baseObj == NULL
	    && status != TCLA_EMPTY && tp->kind == TCLT_SUM && nargs >= 1) {
	int pv = -1, ok = 1, deep = 0;

	for (i = 0; i < nargs; i++) {
	    Tcl_Obj *lab = TclAnnotLabelOf(objv[2 + i]);
	    const char *lt, *sl;
	    Tcl_Size ll;
	    int vi;
	    const TclType *vt;

	    if (lab == NULL) {
		ok = 0;
		continue;
	    }
	    lt = Tcl_GetStringFromObj(lab, &ll);
	    sl = (ll > 1) ? (const char *) memchr(lt + 1, '/', ll - 1) : NULL;
	    vi = TclAnnotLabelIndex(tp, lt);
	    vt = (vi >= 0) ? tp->fields[vi].type : NULL;
	    if (sl != NULL && vt != NULL && vt->kind == TCLT_PRODUCT) {
		deep = 1;		/* {/v/f} : un champ d'une variante */
	    }
	    if (sl == NULL || memchr(sl + 1, '/', ll - (sl + 1 - lt)) != NULL
		    || vt == NULL || vt->kind != TCLT_PRODUCT
		    || (pv >= 0 && vi != pv)
		    || TclTypeFieldIndex(vt, sl + 1) < 0) {
		ok = 0;
	    }
	    if (pv < 0) {
		pv = vi;
	    }
	    Tcl_DecrRefCount(lab);
	}
	if (!ok && deep) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("field labels {/variant/"
		    "field} in a %s constructor must all name fields of the "
		    "same variant", tp->name));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "LABEL", (char *) NULL);
	    return TCL_ERROR;		/* rien n'est encore alloué */
	}
	if (ok) {
	    tagVals = (Tcl_Obj **) Tcl_Alloc(nargs * sizeof(Tcl_Obj *));
	    tagNames = (Tcl_Obj **) Tcl_Alloc(nargs * sizeof(Tcl_Obj *));
	    for (i = 0; i < nargs; i++) {
		Tcl_Obj *t2 = NULL, *lab = TclAnnotLabelOf(objv[2 + i]);
		const char *lt = Tcl_GetString(lab);

		tagNames[i] = Tcl_NewStringObj(strchr(lt + 1, '/') + 1, -1);
		Tcl_IncrRefCount(tagNames[i]);
		Tcl_DecrRefCount(lab);
		tagVals[i] = TclAnnotPopTop(objv[2 + i], &t2);
		Tcl_IncrRefCount(tagVals[i]);
	    }
	    fieldTags = 1;
	    sumTp = tp;
	    sumVar = pv;
	    tp = tp->fields[pv].type;
	}
    }
    /*
     * v16o : set {segment.lien}s {cible:}$u {contenu:}$c, ou positionnel
     * set {segment.lien}s $u $c : la variante choisie par le nom du type,
     * ses arguments construisent le produit de son type (étiquettes,
     * défauts), puis la valeur prend la variante.
     */
    if (forced >= 0 && ctorPath == NULL && baseObj == NULL
	    && tp->fields[forced].type != NULL
	    && tp->fields[forced].type->kind == TCLT_PRODUCT && nargs >= 1) {
	TclType *vt = tp->fields[forced].type;
	int labelled = 0;

	if (nargs == 1) {
	    Tcl_Obj *lab = TclAnnotLabelOf(objv[2]);

	    if (lab != NULL) {
		labelled = TclAnnotLabelIndex(vt, Tcl_GetString(lab)) >= 0;
		Tcl_DecrRefCount(lab);
	    }
	}
	if (nargs > 1 || labelled) {
	    sumTp = tp;
	    sumVar = forced;
	    tp = vt;
	    forced = -1;
	}
    }
    if (baseObj == NULL && status != TCLA_EMPTY) {
	/* set {int}A(k) 5 : une variable typée est un scalaire. Refusé AVANT
	 * toute recherche de variable, pour ne pas laisser de tableau vide. */
	size_t len = strlen(name);
	const char *open = strchr(name, '(');

	if (open != NULL && open != name && len > 0 && name[len - 1] == ')') {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "can't set \"%s\": a typed variable is a scalar, not an array "
		    "element; a constructor path %s names fields of products, "
		    "indices of lists or keys of dicts, and %s is none of these",
		    name, open, tp->name));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "PATH", (char *) NULL);
	    return TCL_ERROR;
	}
    }
    if (baseObj == NULL) {
	/* Le nom lui-même : un littéral du bytecode, dont la représentation
	 * de nom local (index de la variable compilée) sert d'un appel à
	 * l'autre. */
	baseObj = nameObj;
    }
    Tcl_IncrRefCount(baseObj);

    if (status != TCLA_EMPTY && TclTypeIsAny(tp) && ctorPath == NULL
	    && sumTp == NULL && forced < 0) {
	/*
	 * v17e : set {any}v x, set {typed}v x : la valeur telle quelle, son
	 * état vérifié ; pas de contrat (any n'exige rien, un méta-type
	 * n'est vérifié qu'ici).
	 */
	if (nargs != 1) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "wrong # args: should be \"set {%s}varName value\"",
		    tp->name));
	    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
	    goto done;
	}
	valueA = TclTypedConform(interp, tp, objv[2]);
	if (valueA == NULL) {
	    goto done;
	}
	goto store;
    }

    /*
     * 24/11 : set {T}x $v, v d'une forme de T (type def T DEF {-compact}F) :
     * v telle quelle, sans changer de disposition (comme un paramètre {T}).
     */
    if (nargs == 1 && ctorPath == NULL && sumTp == NULL && forced < 0
	    && TclIsAnnotated(objv[2]) && TclAnnotIsSettled(objv[2])) {
	TclType *vt = NULL;

	if (TclAnnotInfo(objv[2], NULL, &vt, NULL, NULL) == 1 && vt != NULL
		&& tp != NULL && vt->formOf != NULL && vt->formOf == tp) {
	    valueA = objv[2];
	    goto store;
	}
	/* 24/11 : v déjà du type T (réglée, sans notes) : telle quelle, au
	 * lieu de la déplier et de revérifier chaque élément (200 000
	 * éléments : 40 ms) */
	if (vt != NULL && vt == tp && tp->kind == TCLT_LIST
		&& TclAnnotNotes(objv[2]) == NULL) {
	    valueA = objv[2];
	    goto store;
	}
    }

    /*
     * Voie rapide : set {T}x a b... d'un produit de scalaires, autant de
     * valeurs nues (sans annotation ni note) que de champs. Chaque valeur
     * est validée en place et partagée par le contenu, sans copie ; au
     * moindre écart (valeur refusée comprise), la voie générale reprend
     * tout et donne son message.
     */
    if (status == TCLA_RAW && ctorPath == NULL && tp->kind == TCLT_PRODUCT
	    && sumTp == NULL
	    && nargs > 0 && nargs == tp->nfields && tp->binLink == NULL) {
	for (i = 0; i < nargs; i++) {
	    TclType *ft = tp->fields[i].type;

	    if (ft == NULL || (ft->kind != TCLT_INT && ft->kind != TCLT_DOUBLE
		    && ft->kind != TCLT_STRING) || ft->binLink != NULL
		    || TclIsAnnotated(objv[2 + i])
		    || TclTypeValidate(NULL, ft, objv[2 + i], -1, NULL)
			    != TCL_OK) {
		break;
	    }
	}
	if (i == nargs) {
	    Tcl_Obj *fresh = Tcl_NewListObj(nargs, objv + 2);

	    valueA = TclNewAnnotatedOwn(fresh, TclTypeRefFor(interp, tp, -1));
	    goto store;
	}
    }

    /*
     * 23/11 : voie rapide pour une liste de nombres ou de chaînes simples,
     * set {list.int}L {*}$valeurs : des valeurs nues, sans règle de
     * conversion pour les éléments : la liste entière est vérifiée d'un
     * coup (comme type cast), au lieu d'un passage par valeur. Au moindre
     * écart, la voie générale reprend tout et donne son message.
     */
    if (status == TCLA_RAW && ctorPath == NULL && tp->kind == TCLT_LIST
	    && sumTp == NULL && forced < 0 && nargs > 1
	    && tp->binLink == NULL && tp->elem != NULL
	    && (tp->elem->kind == TCLT_INT || tp->elem->kind == TCLT_DOUBLE
		|| tp->elem->kind == TCLT_STRING
		|| TclTypeIsNumUnion(tp->elem))	/* (24/11 : num) */
	    && tp->elem->binLink == NULL
	    && !TclTypeHasBareRule(interp, tp->elem)
	    && !TclTypeHasBareRule(interp, tp)) {
	for (i = 0; i < nargs; i++) {
	    if (TclIsAnnotated(objv[2 + i])) {
		break;
	    }
	}
	if (i == nargs) {
	    Tcl_Obj *fresh = Tcl_NewListObj(nargs, objv + 2), *cv;

	    Tcl_IncrRefCount(fresh);
	    cv = TclTypedConform(NULL, tp, fresh);
	    Tcl_DecrRefCount(fresh);
	    if (cv != NULL && !TclIsAnnotated(cv)) {
		if (cv->refCount == 0) {
		    valueA = TclNewAnnotatedOwn(cv, TclTypeRefFor(interp, tp,
			    -1));
		} else {
		    valueA = TclNewAnnotated(interp, tp, -1, cv);
		}
		goto store;
	    }
	    if (cv != NULL) {
		TclDiscard(cv);
	    }
	}
    }

    /*
     * Étiquettes de champ : set {paire}p {nom}jean {age}12. L'annotation en
     * attente la plus récente de CHAQUE argument nomme un champ du produit
     * (le contexte du constructeur passe avant les types globaux, comme le
     * nom d'une variante pour une somme) : construction nommée, ordre libre,
     * les autres champs à leur défaut. Aucun argument étiqueté : lecture
     * positionnelle. Un mélange est une erreur.
     */
    if (ctorPath == NULL && status != TCLA_EMPTY && tp->kind == TCLT_PRODUCT
	    && nargs >= 1 && !fieldTags) {
	Tcl_Size ntag = 0;

	tagVals = (Tcl_Obj **) Tcl_Alloc(nargs * sizeof(Tcl_Obj *));
	tagNames = (Tcl_Obj **) Tcl_Alloc(nargs * sizeof(Tcl_Obj *));
	for (i = 0; i < nargs; i++) {
	    Tcl_Obj *top = NULL, *v = NULL;
	    int bare = 0;
	    Tcl_Obj *pd = TclAnnotPending(objv[2 + i]);
	    Tcl_Size npd = 0;

	    Tcl_IncrRefCount(pd);
	    Tcl_ListObjLength(NULL, pd, &npd);
	    if (npd > 0) {
		Tcl_ListObjIndex(NULL, pd, npd - 1, &top);
	    }
	    if (top != NULL
		    && TclAnnotLabelIndex(tp, Tcl_GetString(top)) >= 0) {
		/* v16l : {/nom}valeur, une étiquette de champ */
		Tcl_Obj *t2 = NULL;

		v = TclAnnotPopTop(objv[2 + i], &t2);
		bare = 0;
	    } else if (top != NULL) {
		/* 12 décembre : {nom}valeur, le nom d'un champ */
		Tcl_Size bi;

		if (TclAnnotBareMember(interp, tp, Tcl_GetString(top), &bi)
			!= TCL_OK) {
		    Tcl_DecrRefCount(pd);
		    nargs = i;
		    tagNames[i] = tagVals[i] = NULL;
		    goto tagError;
		}
		if (bi >= 0) {
		    Tcl_Obj *t2 = NULL;

		    v = TclAnnotPopTop(objv[2 + i], &t2);
		    bare = 1;
		}
	    }
	    tagVals[i] = v;
	    if (v != NULL) {
		/* le nom du champ, sans la barre */
		Tcl_Size tl;
		const char *tt = Tcl_GetStringFromObj(top, &tl);

		tagNames[i] = bare ? Tcl_NewStringObj(tt, tl)
			: Tcl_NewStringObj(tt + 1, tl - 1);
	    } else {
		tagNames[i] = NULL;
	    }
	    if (v != NULL) {
		Tcl_IncrRefCount(v);
		Tcl_IncrRefCount(tagNames[i]);
		ntag++;
	    }
	    Tcl_DecrRefCount(pd);
	}
	if (ntag == 0) {
	    /* Aucune étiquette de ce produit : une étiquette d'un AUTRE
	     * produit ({aut.nom}x) est une erreur, pas une lecture
	     * positionnelle silencieuse. */
	    for (i = 0; i < nargs; i++) {
		Tcl_Obj *pd = TclAnnotPending(objv[2 + i]), *top = NULL;
		Tcl_Size npd = 0, tl;
		const char *tt;
		int foreign = 0;

		Tcl_IncrRefCount(pd);
		Tcl_ListObjLength(NULL, pd, &npd);
		if (npd > 0) {
		    Tcl_ListObjIndex(NULL, pd, npd - 1, &top);
		}
		if (top != NULL) {
		    tt = Tcl_GetStringFromObj(top, &tl);
		    foreign = ForeignFieldTag(interp, tp, tt, tl);
		}
		Tcl_DecrRefCount(pd);
		if (foreign) {
		    goto done;
		}
	    }
	}
	if (0) {
	  tagError:
	    /* tagVals/tagNames remplis jusqu'à i exclu : libérés par done */
	    for (i = nargs; i < (Tcl_Size) (objc - 2); i++) {
		tagVals[i] = tagNames[i] = NULL;
	    }
	    goto done;
	}
	if (ntag == nargs) {
	    fieldTags = 1;
	} else if (ntag > 0) {
	    /* Une annotation inconnue à côté d'étiquettes : un champ mal
	     * nommé, plus probablement qu'un mélange voulu. */
	    for (i = 0; i < nargs; i++) {
		Tcl_Obj *pd, *top = NULL;
		Tcl_Size npd = 0;

		if (tagVals[i] != NULL) {
		    continue;
		}
		pd = TclAnnotPending(objv[2 + i]);
		Tcl_IncrRefCount(pd);
		Tcl_ListObjLength(NULL, pd, &npd);
		if (npd > 0) {
		    Tcl_ListObjIndex(NULL, pd, npd - 1, &top);
		}
		if (top != NULL && (TclAnnotIsUnknown(interp, top)
			|| Tcl_GetString(top)[0] == '/')) {
		    Tcl_Size tl;
		    const char *tt = Tcl_GetStringFromObj(top, &tl);

		    if (ForeignFieldTag(interp, tp, tt, tl)) {
			Tcl_DecrRefCount(pd);
			goto done;
		    }
		    Tcl_Size ul;
		    const char *ut = Tcl_GetStringFromObj(top, &ul);

		    if (TclLabelIs(ut, ul)) {
			ut++;		/* {/href} : le nom, sans la barre */
			ul--;
		    }
		    Tcl_SetObjResult(interp, sumTp != NULL ? Tcl_ObjPrintf(
			    "unknown field \"%.*s\" in %s/%s", (int) ul, ut,
			    sumTp->variantOf != NULL ? sumTp->variantOf->name
			    : sumTp->name, Tcl_GetString(
				sumTp->fields[sumVar].name))
			    : Tcl_ObjPrintf("unknown field \"%.*s\" in %s",
			    (int) ul, ut, tp->name));
		    Tcl_SetErrorCode(interp, "TCL", "TYPE", "FIELD",
			    (char *) NULL);
		    Tcl_DecrRefCount(pd);
		    goto done;
		}
		Tcl_DecrRefCount(pd);
	    }
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "can't mix values named by a field label ({/field}value) "
		    "and positional values in a %s constructor: name every "
		    "field, or none", tp->name));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "FIELD", (char *) NULL);
	    goto done;
	}
    }

    /* Valeur à stocker. */
    if (status == TCLA_EMPTY) {			/* set {}j 10 : sans type */
	if (nargs != 1) {
	    WrongArgs(interp, "should be \"set {}varName value\"");
	    goto done;
	}
	/* Le contrat est levé ; la valeur perd son type résolu et garde sa
	 * pile, sans que rien n'y soit résolu (le constructeur suivant le
	 * fera). */
	if (TclAnnotSettle(interp, objv[2], NULL, TCLA_SETTLE_KEEP, &valueA)
		!= TCL_OK) {
	    valueA = NULL;
	    goto done;
	}
	if (valueA == objv[2] && TclAnnotInfo(valueA, NULL, NULL, NULL,
		NULL) == 1) {
	    valueA = Tcl_DuplicateObj(TCL_ANNOT_CONTENT(objv[2]));
	}
    } else {
	/* Chaque valeur passe par le résolveur, dans le contexte du type
	 * déclaré quand il n'y en a qu'une. */
	sa = (Tcl_Obj **) Tcl_Alloc((nargs > 0 ? nargs : 1)
		* sizeof(Tcl_Obj *));
	for (i = 0; i < nargs; i++) {
	    Tcl_Obj *one;
	    const TclType *ctx = (nargs == 1) ? tp : NULL;

	    /* v16l : le contexte d'un argument positionnel est le type de son
	     * champ, ou des éléments d'une liste, pour qu'une étiquette de
	     * variante {/v} y soit lue. */
	    if (nargs > 1 && tp->kind == TCLT_PRODUCT && nargs == tp->nfields) {
		ctx = tp->fields[i].type;
	    } else if (nargs > 1 && tp->kind == TCLT_LIST) {
		ctx = tp->elem;
	    }
	    if (fieldTags) {		/* le contexte : le type du champ */
		ctx = tp->fields[TclTypeFieldIndex(tp,
			Tcl_GetString(tagNames[i]))].type;
	    }
	    if (TclAnnotSettle(interp, fieldTags ? tagVals[i] : objv[2 + i],
		    ctx, (!(nargs > 1 && tp->kind == TCLT_LIST)
		    && (ctx == NULL || TclTypeIsPlainString(ctx)))
		    ? TCLA_SETTLE_NOTES : 0, &one) != TCL_OK) {
		/* 6 décembre : {list} sans paramètre reçoit des éléments
		 * typés ou annotés (comme list.any) */
		nargs = i;		/* libérer seulement les précédents */
		goto done;
	    }
	    Tcl_IncrRefCount(one);
	    sa[i] = one;
	}
	if (nargs == 1 && !fieldTags) {
	    pend = TclAnnotPending(sa[0]);
	    Tcl_IncrRefCount(pend);
	    Tcl_ListObjLength(NULL, pend, &np);
	    if (np > 0) {
		Tcl_Obj *top = NULL;
		Tcl_Size tl;
		const char *tt;

		Tcl_ListObjIndex(NULL, pend, np - 1, &top);
		tt = (top != NULL) ? Tcl_GetStringFromObj(top, &tl) : "";
		if (top != NULL && tp->kind == TCLT_SUM
			&& TclAnnotLabelIndex(tp, tt) >= 0) {
		    /* {circle:}$x (v16l) : la variante choisie est lue, pas
		     * gardée, que la valeur soit typée ou non (v18b : une
		     * chaîne {/some/celsius} reste pour le constructeur, qui
		     * restreint la charge) */
		    if (memchr(tt + 1, '/', tl - 1) == NULL) {
			Tcl_ListObjReplace(NULL, pend, np - 1, 1, 0, NULL);
			np--;
		    }
		} else if (top != NULL && TclLabelIs(tt, tl)
			&& tp->kind != TCLT_LIST && tp->kind != TCLT_DICT) {
		    /* (une liste ou un dict : l'étiquette est celle de
		     * l'élément, lue par le constructeur de l'élément) */
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			    "label {%s} names no %s of %s", tt,
			    tp->kind == TCLT_SUM ? "variant" : "field",
			    tp->name));
		    Tcl_SetErrorCode(interp, "TCL", "TYPE", "LABEL",
			    (char *) NULL);
		    goto done;
		}
	    }
	}
	if (ctorPath != NULL) {
	    if (TclTypePathConstruct(interp, tp, ctorPath, nargs, sa, &c,
		    &variant)
		    != TCL_OK) {
		goto done;
	    }
	} else if (fieldTags) {
	    Tcl_Obj **pairs = (Tcl_Obj **) Tcl_Alloc(2 * nargs
		    * sizeof(Tcl_Obj *));
	    int brc;

	    for (i = 0; i < nargs; i++) {
		pairs[2 * i] = tagNames[i];
		pairs[2 * i + 1] = sa[i];
	    }
	    brc = TclBuildProductNamed(interp, tp, 2 * nargs, pairs, &c);
	    Tcl_Free(pairs);
	    if (brc != TCL_OK) {
		goto done;
	    }
	} else if (BuildValue(interp, tp, forced, nargs, sa, &c, &variant)
		!= TCL_OK) {
	    goto done;
	}
	/*
	 * BuildList et BuildDict ne valident que les éléments : l'arité d'une
	 * liste et les clés d'un dictionnaire se vérifient sur le conteneur
	 * entier, et les clés manquantes reçoivent leur valeur par défaut.
	 * c est un objet privé (refcount 0), modifiable en place.
	 */
	if ((tp->kind == TCLT_LIST || tp->kind == TCLT_DICT)
		&& TclTypeComplete(interp, tp, c, -1, NULL) != TCL_OK) {
	    TclDiscard(c);
	    goto done;
	}
	if (sumTp != NULL) {		/* le produit d'une variante */
	    tp = sumTp;
	    variant = sumVar;
	    if (TclSumTagged(tp)) {	/* v16w : la valeur écrit sa variante */
		Tcl_Obj *w = TclSumMake(tp, variant, c);

		TclDiscard(c);
		c = w;
	    }
	}
	if (c->refCount == 0) {		/* privé : pris, pas recopié */
	    valueA = TclNewAnnotatedOwn(c, TclTypeRefFor(interp, tp, variant));
	} else {
	    valueA = TclNewAnnotated(interp, tp, variant, c);
	    TclDiscard(c);
	}
	if (nargs == 1) {
	    TclTypedSetSource(valueA, sa[0]);	/* 14 déc. : un texte, source */
	}
	if (np > 0 && tp->kind == TCLT_SUM) {
	    /* v18b : la chaîne {/some/celsius}, lue par le constructeur, ne
	     * suit pas la valeur */
	    Tcl_Obj *top = NULL;
	    Tcl_Size tl;
	    const char *tt;

	    Tcl_ListObjIndex(NULL, pend, np - 1, &top);
	    tt = (top != NULL) ? Tcl_GetStringFromObj(top, &tl) : "";
	    if (top != NULL && TclLabelIs(tt, tl)
		    && TclAnnotLabelIndex(TclTypeSumRoot(tp), tt) >= 0) {
		if (Tcl_IsShared(pend)) {
		    Tcl_Obj *p2 = Tcl_DuplicateObj(pend);

		    Tcl_IncrRefCount(p2);
		    Tcl_DecrRefCount(pend);
		    pend = p2;
		}
		Tcl_ListObjReplace(NULL, pend, np - 1, 1, 0, NULL);
		np--;
	    }
	}
	if (np > 0) {
	    Tcl_Obj *withP = TclAnnotWithPending(valueA, pend);

	    if (withP != valueA) {
		TclDiscard(valueA);
		valueA = withP;
	    }
	}
	if (nargs == 1 && !fieldTags) {
	    Tcl_Obj *withX = TclAnnotKeepExpired(valueA, sa[0]);	/* v16m */

	    if (withX != valueA) {
		TclDiscard(valueA);
		valueA = withX;
	    }
	}
    }
  store:
    Tcl_IncrRefCount(valueA);

    /* La variable : scalaire seulement (v1), liens suivis. */
    varPtr = TclObjLookupVarEx(interp, baseObj, NULL, TCL_LEAVE_ERR_MSG,
	    "set", 1, 0, &arrayPtr);
    if (varPtr == NULL) {
	goto done;
    }
    while (TclIsVarLink(varPtr)) {
	varPtr = varPtr->value.linkPtr;
    }
    if (arrayPtr != NULL || TclIsVarArray(varPtr)
	    || TclIsVarArrayElement(varPtr)) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"can't declare \"%s\" as typed: typed variables must be "
		"scalars", name));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "NOTSCALAR", (char *) NULL);
	goto done;
    }

    /*
     * Déclaration : le nouveau contrat REMPLACE l'ancien. On lève le bit
     * pour que l'écriture passe par la branche "adoption" de
     * TclTypedVarPrepareWrite, puis on le restaure en cas d'échec (en
     * relisant la variable : elle a pu être détruite).
     */
    hadBit = varPtr->flags & (VAR_TYPED|VAR_CONTRACT);
    varPtr->flags &= ~(VAR_TYPED|VAR_CONTRACT);
    SettleSuspend(1);			/* valueA est déjà résolue */
    res = TclPtrSetVar(interp, (Tcl_Var) varPtr, NULL, baseObj, NULL, valueA,
	    TCL_LEAVE_ERR_MSG);
    SettleSuspend(-1);
    if (res == NULL) {
	if (hadBit) {
	    /* la variable a pu disparaître pendant l'échec (créée par la
	     * recherche, puis nettoyée) : la relire au lieu de varPtr */
	    Var *again, *arr2;

	    again = TclObjLookupVarEx(interp, baseObj, NULL, 0, "set", 0, 0,
		    &arr2);
	    while (again != NULL && TclIsVarLink(again)) {
		again = again->value.linkPtr;
	    }
	    if (again != NULL) {
		again->flags |= hadBit;
	    }
	}
	goto done;
    }
    if (status != TCLA_EMPTY && (varPtr->flags & VAR_TYPED)
	    && !TclTypeIsAny(tp)) {	/* v17e : any, méta-type : aucun */
	varPtr->flags |= VAR_CONTRACT;	/* seul le nom donne un contrat */
    }
    Tcl_SetObjResult(interp, res);
    rc = TCL_OK;

  done:
    if (rc != TCL_OK && sumTp != NULL && !tp->nominal) {
	/* le produit anonyme d'une variante : nommé S/v dans le message */
	Tcl_Obj *nm = Tcl_ObjPrintf("%s/%s", sumTp->variantOf != NULL
		? sumTp->variantOf->name : sumTp->name,
		Tcl_GetString(sumTp->fields[sumVar].name));

	Tcl_IncrRefCount(nm);
	TclTypeResultRename(interp, tp->name, Tcl_GetString(nm));
	Tcl_DecrRefCount(nm);
    }
    if (valueA != NULL) {
	Tcl_DecrRefCount(valueA);
    }
    if (sa != NULL) {
	for (i = 0; i < nargs; i++) {
	    Tcl_DecrRefCount(sa[i]);
	}
	Tcl_Free(sa);
    }
    if (pend != NULL) {
	Tcl_DecrRefCount(pend);
    }
    if (ctorPath != NULL) {
	Tcl_Free(ctorPath);
    }
    if (tagVals != NULL) {
	for (i = 0; i < objc - 2; i++) {
	    if (tagVals[i] != NULL) {
		Tcl_DecrRefCount(tagVals[i]);
		Tcl_DecrRefCount(tagNames[i]);
	    }
	}
	Tcl_Free(tagVals);
	Tcl_Free(tagNames);
    }
    if (rc != TCL_OK && tp != NULL && tp->kind == TCLT_SUM
	    && ctorPath == NULL && nargs == 1) {
	/* Variantes également strictes de la somme déclarée : proposer
	 * aussi le chemin, avec le nom de la variable. */
	Tcl_Obj *opts = Tcl_GetReturnOptions(interp, TCL_ERROR), *ec = NULL;
	Tcl_Obj *key = Tcl_NewStringObj("-errorcode", -1), **ev;
	Tcl_Size nev;

	Tcl_IncrRefCount(opts);
	Tcl_IncrRefCount(key);
	if (Tcl_DictObjGet(NULL, opts, key, &ec) == TCL_OK && ec != NULL
		&& Tcl_ListObjGetElements(NULL, ec, &nev, &ev) == TCL_OK
		&& nev == 5 && strcmp(Tcl_GetString(ev[2]), "AMBIGUOUS") == 0
		&& strcmp(Tcl_GetString(ev[3]), tp->name) == 0
		&& Tcl_GetString(ev[4])[0] != '\0') {
	    Tcl_Obj *m = Tcl_DuplicateObj(Tcl_GetObjResult(interp));
	    Tcl_Obj *val = Tcl_NewStringObj(
		    Tcl_GetString(TCL_ANNOT_CONTENT(objv[2])), -1);
	    Tcl_Obj *q = Tcl_NewListObj(1, &val);

	    Tcl_IncrRefCount(q);
	    Tcl_AppendPrintfToObj(m, ", or set {%s}%s(%s) %s", tp->name,
		    Tcl_GetString(baseObj), Tcl_GetString(ev[4]),
		    Tcl_GetString(q));
	    Tcl_DecrRefCount(q);
	    Tcl_SetObjResult(interp, m);
	}
	Tcl_DecrRefCount(key);
	Tcl_DecrRefCount(opts);
    }
    Tcl_DecrRefCount(baseObj);
    return rc;
}

/*
 * ====================================================================
 * POINTS D'ACCROCHE DANS LE NOYAU (à confirmer par lecture de la source)
 * ====================================================================
 *
 *  1. tclInt.h : VAR_TYPED (bit libre) ; l'ajouter aux masques
 *     TclIsVarDirectWritable, TclIsVarDirectModifyable et
 *     TclIsVarDirectUnsettable.
 *  2. tclVar.c, TclPtrSetVarIdx : en tête,
 *	    rc = TclTypedVarPrepareWrite(interp, varPtr, &newValuePtr,
 *		    &flags, &tmp);
 *	    if (rc != TCL_OK) return NULL;
 *     après le stockage : TclTypedVarAfterStore(varPtr);
 *     puis  if (tmp) Tcl_DecrRefCount(tmp);
 *  3. tclVar.c, UnsetVarStruct : varPtr->flags &= ~VAR_TYPED.
 *  4. tclCmdMZ.c, Tcl_SetObjCmd, en tête :
 *	    if (objc >= 2) {
 *		if (TclIsAnnotated(objv[1])) {
 *		    return TclSetAnnotatedCmd(interp, objc, objv);
 *		}
 *		rc = TclSetPathCmd(interp, objc, objv);
 *		if (rc != TCL_CONTINUE) return rc;
 *	    }
 *  5. tclParse.c / tclCompile.c : mot annoté {expr}suffixe -> couple
 *     (type, suffixe) ; littéral : TclNewRawAnnotation + ajout au tableau
 *     de littéraux SANS hachage (TclAddLiteralObj ?) ; substitution :
 *     instruction qui enveloppe la valeur à l'exécution. TclCompileSetCmd
 *     refuse de compiler tout "set" dont un mot est annoté.
 *  6. Fonctions de conversion (nombres, booléens, listes, dicts, chaînes
 *     Unicode, octets) : TclAnnotUnwrap en tête.
 *  7. Lecture $x(chemin) là où Tcl lève "variable isn't array" : si la
 *     valeur est annotée, TclTypePathRead.
 *  8. Tcl_CreateInterp / Tcl_Init : TclTypesInit(interp).
 *
 * À VÉRIFIER dans la source de Tcl 9.0 : les masques TclIsVarDirect*,
 * un bit libre pour VAR_TYPED, TclObjLookupVarEx (signature, suivi des
 * liens), TclIsVarLink / TclIsVarArray / TclIsVarArrayElement,
 * TclInvalidateStringRep, TCL_OBJTYPE_V0, Tcl_StoreInternalRep,
 * Tcl_InitStringRep, Tcl_CreateObjCommand2, la stabilité de
 * compiledLocals pendant la vie d'un frame, et la disponibilité de
 * TclAddLiteralObj.
 */

/*
 * "x is T = v" dans expr : comme set {T}x, la déclaration donne le contrat.
 * typed est la valeur déjà annotée du type T.
 */
Tcl_Obj *
TclTypedVarDeclare(Tcl_Interp *interp, Tcl_Obj *nameObj, Tcl_Obj *typed)
{
    Var *varPtr, *arrayPtr;

    varPtr = TclObjLookupVarEx(interp, nameObj, NULL, TCL_LEAVE_ERR_MSG,
	    "set", 1, 0, &arrayPtr);
    if (varPtr == NULL) {
	return NULL;
    }
    return TclTypedVarDeclareVar(interp, varPtr, arrayPtr, nameObj, typed);
}

/*
 * La même chose, la variable déjà trouvée (variable locale compilée :
 * instruction declareLocal, arrayPtr NULL).
 */
Tcl_Obj *
TclTypedVarDeclareVar(Tcl_Interp *interp, Var *varPtr, Var *arrayPtr,
	Tcl_Obj *nameObj, Tcl_Obj *typed)
{
    Tcl_Obj *res;
    int hadBit;

    while (TclIsVarLink(varPtr)) {
	varPtr = varPtr->value.linkPtr;
    }
    hadBit = varPtr->flags & (VAR_TYPED|VAR_CONTRACT);
    varPtr->flags &= ~(VAR_TYPED|VAR_CONTRACT);
    if (arrayPtr == NULL && TclIsVarDirectWritable(varPtr)
	    && !TclIsVarArray(varPtr) && TclAnnotIsSettled(typed)) {
	/*
	 * Cas courant (variable locale sans trace, valeur typée sans note) :
	 * TclPtrSetVar n'aurait rien à résoudre ; écriture directe, le
	 * contrat est posé.
	 */
	Tcl_Obj *old = varPtr->value.objPtr;

	if (old != typed) {
	    Tcl_IncrRefCount(typed);
	    varPtr->value.objPtr = typed;
	    if (old != NULL) {
		TclDecrRefCount(old);
	    }
	}
	varPtr->flags |= VAR_TYPED|VAR_CONTRACT;
	return typed;
    }
    /* la variable est déjà trouvée : pas de seconde recherche par nom */
    (void) SettleDeclaring(1);
    res = TclPtrSetVar(interp, (Tcl_Var) varPtr, (Tcl_Var) arrayPtr, nameObj,
	    NULL, typed, TCL_LEAVE_ERR_MSG);
    (void) SettleDeclaring(-1);
    if (res == NULL) {
	if (hadBit) {
	    /* la variable a pu disparaître pendant l'échec (créée par la
	     * recherche, puis nettoyée) : la relire au lieu de varPtr */
	    Var *again, *arr2;

	    again = TclObjLookupVarEx(interp, nameObj, NULL, 0, "set", 0, 0,
		    &arr2);
	    while (again != NULL && TclIsVarLink(again)) {
		again = again->value.linkPtr;
	    }
	    if (again != NULL) {
		again->flags |= hadBit;
	    }
	}
	return NULL;
    }
    if (varPtr->flags & VAR_TYPED) {
	varPtr->flags |= VAR_CONTRACT;
    }
    return res;
}

/*
 * Essai : redéclaration par un nom annoté ({T}M) dans toute commande qui
 * écrit (lappend, lset, incr, dict set...). La valeur courante est convertie
 * en T et la variable reçoit le contrat ; {}M lève le contrat.
 */
int
TclTypedVarRedeclare(Tcl_Interp *interp, Var *varPtr, Tcl_Obj *nameObj)
{
    Tcl_Obj *raw = NULL, *cur, *res, *content;
    TclType *tp;
    Tcl_Size len;
    const char *text;

    if (TclAnnotInfo(nameObj, NULL, NULL, NULL, &raw) != 2 || raw == NULL) {
	return TCL_OK;
    }
    while (TclIsVarLink(varPtr)) {
	varPtr = varPtr->value.linkPtr;
    }
    if (TclIsVarArray(varPtr)) {
	return TCL_OK;
    }
    text = Tcl_GetStringFromObj(raw, &len);
    cur = varPtr->value.objPtr;
    if (len == 0) {				/* {}M : contrat levé */
	varPtr->flags &= ~VAR_CONTRACT;
	if (cur != NULL && TclAnnotInfo(cur, &content, NULL, NULL, NULL) == 1) {
	    Tcl_IncrRefCount(content);
	    varPtr->value.objPtr = content;
	    Tcl_DecrRefCount(cur);
	}
	TclTypedVarAfterStore(varPtr);
	return TCL_OK;
    }
    tp = TclTypeParse(interp, text, len);
    if (tp == NULL) {
	return TCL_ERROR;
    }
    if (cur == NULL) {
	return TCL_OK;		/* variable neuve : pas de valeur à typer */
    }
    {
	/* Comme set M {T}$M puis contrat : un cast de la valeur courante. */
	Tcl_Obj *typed = NULL, *plainName = NULL;
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	(void) res;
	TclAnnotInfo(nameObj, &plainName, NULL, NULL, NULL);
	/* Le nouveau contrat part du contenu : il remplace l'ancien type. */
	if (TclAnnotInfo(cur, &content, NULL, NULL, NULL) == 1) {
	    cur = content;
	}
	Tcl_IncrRefCount(cur);
	if (TclAnnotateValue(interp, raw, cur, &typed) != TCL_OK) {
	    Tcl_DecrRefCount(cur);
	    Tcl_DiscardInterpState(st);
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(typed);
	Tcl_DecrRefCount(cur);
	if (TclTypedVarDeclare(interp, plainName, typed) == NULL) {
	    Tcl_DecrRefCount(typed);
	    Tcl_DiscardInterpState(st);
	    return TCL_ERROR;
	}
	Tcl_DecrRefCount(typed);
	(void) Tcl_RestoreInterpState(interp, st);
    }
    return TCL_OK;
}

/*
 * 24/11 : lappend L a b ... (bytecode lappendList) dans une liste typée :
 * chaque élément vérifié seul et ajouté sur place (le chemin d'un lappend
 * à un élément), au lieu de copier la liste entière et de la revérifier à
 * chaque appel (quadratique : 100 000 points construits un à un prenaient
 * 145 s). Tout ou rien : les éléments sont d'abord tous vérifiés ; au
 * moindre refus, TCL_CONTINUE et le chemin ordinaire donne son message.
 */
int
TclTypedVarLappendElems(Tcl_Interp *interp, Var *varPtr, Tcl_Size objc,
	Tcl_Obj *const objv[], int index, Tcl_Obj **resultPtr)
{
    Tcl_Obj *cur = varPtr->value.objPtr, *res = NULL;
    TclType *tp = NULL;
    Tcl_Size k;

    if (cur == NULL || TclIsVarArray(varPtr) || TclIsVarUndefined(varPtr)
	    || TclAnnotInfo(cur, NULL, &tp, NULL, NULL) != 1 || tp == NULL
	    || tp->kind != TCLT_LIST || tp->arity >= 0 || tp->elem == NULL
	    || (tp->lenRange && tp->lenMax >= 0) || tp->binDyn != NULL
	    || !PlainElemType(tp->elem, 0)) {
	return TCL_CONTINUE;
    }
    for (k = 0; k < objc; k++) {
	Tcl_Obj *e;
	int ok;

	if (TclIsAnnotated(objv[k])) {
	    return TCL_CONTINUE;
	}
	e = Tcl_DuplicateObj(objv[k]);
	Tcl_IncrRefCount(e);
	ok = (TclTypeComplete(NULL, tp->elem, e, -1, NULL) == TCL_OK);
	Tcl_DecrRefCount(e);
	if (!ok) {
	    return TCL_CONTINUE;
	}
    }
    if (objc == 0) {
	*resultPtr = cur;
	return TCL_OK;
    }
    for (k = 0; k < objc; k++) {
	res = TclPtrSetVarIdx(interp, varPtr, NULL, NULL, NULL, objv[k],
		TCL_APPEND_VALUE | TCL_LIST_ELEMENT | TCL_LEAVE_ERR_MSG, index);
	if (res == NULL) {
	    return TCL_ERROR;
	}
    }
    *resultPtr = res;
    return TCL_OK;
}
