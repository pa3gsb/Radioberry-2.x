#include "report.h"

#include <stdarg.h>
#include <string.h>
#include <time.h>

int verbose;

const char *status_name(enum status st)
{
	switch (st) {
	case ST_PASS: return "PASS";
	case ST_WARN: return "WARN";
	case ST_FAIL: return "FAIL";
	default:      return "SKIP";
	}
}

void vlog(const char *fmt, ...)
{
	va_list ap;
	if (!verbose)
		return;
	va_start(ap, fmt);
	fputs("     . ", stdout);
	vprintf(fmt, ap);
	fputc('\n', stdout);
	va_end(ap);
}

struct result *report_begin(struct report *rep, const char *id, const char *name)
{
	if (rep->n >= MAX_RESULTS)
		return &rep->r[MAX_RESULTS - 1];
	struct result *r = &rep->r[rep->n++];
	memset(r, 0, sizeof *r);
	snprintf(r->id, sizeof r->id, "%s", id);
	snprintf(r->name, sizeof r->name, "%s", name);
	r->st = ST_SKIP;
	return r;
}

void report_value(struct result *r, const char *key, const char *fmt, ...)
{
	va_list ap;
	if (r->nvals >= MAX_VALUES)
		return;
	struct kv *kv = &r->vals[r->nvals++];
	snprintf(kv->key, sizeof kv->key, "%s", key);
	va_start(ap, fmt);
	vsnprintf(kv->val, sizeof kv->val, fmt, ap);
	va_end(ap);
}

void report_set(struct result *r, enum status st, const char *msg, const char *hint)
{
	r->st = st;
	snprintf(r->msg, sizeof r->msg, "%s", msg ? msg : "");
	snprintf(r->hint, sizeof r->hint, "%s", hint ? hint : "");
}

void report_print_line(const struct result *r)
{
	char label[64];
	snprintf(label, sizeof label, "[%s] %s", r->id, r->name);
	printf("%-30s %s  %s\n", label, status_name(r->st), r->msg);
	if (r->hint[0] && r->st != ST_PASS)
		printf("     hint: %s\n", r->hint);
	fflush(stdout);
}

/* Korte samenvatting om te delen (bijvoorbeeld op een forum): systeem, een regel per laag,
 * en de hint bij elke WARN of FAIL. Zonder het serienummer van de Pi. */
void report_print_forum(const struct report *rep)
{
	unsigned npass = 0, nwarn = 0, nfail = 0;
	for (unsigned i = 0; i < rep->n; i++) {
		if (rep->r[i].st == ST_PASS) npass++;
		else if (rep->r[i].st == ST_WARN) nwarn++;
		else if (rep->r[i].st == ST_FAIL) nfail++;
	}
	printf("\n----- cut below: rbtest report to share -----\n");
	printf("rbtest %s | %s\n", RBTEST_VERSION, rep->pi_model[0] ? rep->pi_model : "unknown Pi");
	printf("%s | kernel %s\n", rep->os[0] ? rep->os : "unknown OS", rep->kernel);
	printf("FPGA %s | SPI %s | driver: %s\n",
	       rep->device[0] ? rep->device : "unknown",
	       rep->spi_backend[0] ? rep->spi_backend : "-",
	       rep->driver[0] ? rep->driver : "-");
	printf("result: %u PASS, %u WARN, %u FAIL\n", npass, nwarn, nfail);
	for (unsigned i = 0; i < rep->n; i++) {
		const struct result *r = &rep->r[i];
		if (r->st == ST_SKIP && !r->msg[0])
			continue;
		printf("[%s] %s: %s  %s\n", r->id, r->name, status_name(r->st), r->msg);
		if (r->hint[0] && (r->st == ST_WARN || r->st == ST_FAIL))
			printf("     hint: %s\n", r->hint);
	}
	printf("----- cut above -----\n");
	fflush(stdout);
}

static void json_str(FILE *f, const char *s)
{
	fputc('"', f);
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\')
			fprintf(f, "\\%c", c);
		else if (c == '\n')
			fputs("\\n", f);
		else if (c < 0x20)
			fprintf(f, "\\u%04x", c);
		else
			fputc(c, f);
	}
	fputc('"', f);
}

int report_write_json(const struct report *rep, const char *path)
{
	FILE *f = fopen(path, "w");
	if (!f)
		return -1;

	char ts[32];
	time_t now = time(NULL);
	strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%SZ", gmtime(&now));

	fprintf(f, "{\n  \"tool\": \"rbtest\",\n  \"version\": \"%s\",\n  \"time\": \"%s\",\n",
	        RBTEST_VERSION, ts);
	fputs("  \"device\": ", f);      json_str(f, rep->device);      fputs(",\n", f);
	fputs("  \"spi_backend\": ", f); json_str(f, rep->spi_backend); fputs(",\n", f);
	fputs("  \"gpiochip\": ", f);    json_str(f, rep->gpiochip);    fputs(",\n", f);
	fputs("  \"pi_model\": ", f);    json_str(f, rep->pi_model);    fputs(",\n", f);
	fputs("  \"pi_serial\": ", f);   json_str(f, rep->pi_serial);   fputs(",\n", f);
	fputs("  \"os\": ", f);          json_str(f, rep->os);          fputs(",\n", f);
	fputs("  \"kernel\": ", f);      json_str(f, rep->kernel);      fputs(",\n", f);
	fputs("  \"driver\": ", f);      json_str(f, rep->driver);      fputs(",\n", f);
	fputs("  \"layers\": [\n", f);
	for (unsigned i = 0; i < rep->n; i++) {
		const struct result *r = &rep->r[i];
		fputs("    { \"id\": ", f);    json_str(f, r->id);
		fputs(", \"name\": ", f);      json_str(f, r->name);
		fprintf(f, ", \"status\": \"%s\"", status_name(r->st));
		fputs(", \"message\": ", f);   json_str(f, r->msg);
		fputs(", \"hint\": ", f);      json_str(f, r->hint);
		fputs(", \"values\": {", f);
		for (unsigned k = 0; k < r->nvals; k++) {
			fputs(k ? ", " : " ", f);
			json_str(f, r->vals[k].key);
			fputs(": ", f);
			json_str(f, r->vals[k].val);
		}
		fprintf(f, "%s}}%s\n", r->nvals ? " " : "", i + 1 < rep->n ? "," : "");
	}
	fputs("  ]\n}\n", f);
	return fclose(f);
}
