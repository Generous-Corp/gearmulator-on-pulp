/* gmClapFactsProbe <module> <bundle path>: loads a built CLAP the way a host does, reads its descriptors, creates the plug-in and
 * initialises it, which makes the product's processor. With GM_PULP_FACTS_STRICT=1 in the environment a descriptor fact
 * that differs from the made processor's buses or MIDI flags aborts the process, so the test (gm_pulp_descriptor_facts_test)
 * fails when a product's buses change and its entry point's facts do not. */
#include <clap/clap.h>
#include <dlfcn.h>
#include <stdio.h>

static const void* hostExtension(const clap_host_t* h, const char* id) { (void)h; (void)id; return NULL; }
static void hostNop(const clap_host_t* h) { (void)h; }

int main(int _argc, char** _argv)
{
	if (_argc != 3) { fprintf(stderr, "usage: %s <module> <bundle path>\n", _argv[0]); return 2; }
	void* h = dlopen(_argv[1], RTLD_LOCAL | RTLD_NOW);
	if (!h) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 2; }
	const clap_plugin_entry_t* e = (const clap_plugin_entry_t*)dlsym(h, "clap_entry");
	if (!e || !e->init(_argv[2])) { fprintf(stderr, "clap_entry init failed\n"); return 2; }
	const clap_plugin_factory_t* f = (const clap_plugin_factory_t*)e->get_factory(CLAP_PLUGIN_FACTORY_ID);
	if (!f || f->get_plugin_count(f) < 1) { fprintf(stderr, "no plug-in in the factory\n"); return 2; }
	for (uint32_t i = 0; i < f->get_plugin_count(f); ++i)
	{
		const clap_plugin_descriptor_t* d = f->get_plugin_descriptor(f, i);
		printf("%s\n", d->id);
		clap_host_t host = {CLAP_VERSION, NULL, "gmClapFactsProbe", "test", "", "1", hostExtension, hostNop, hostNop, hostNop};
		const clap_plugin_t* p = f->create_plugin(f, &host, d->id);
		if (!p || !p->init(p)) { fprintf(stderr, "create or init failed for %s\n", d->id); return 1; }
		p->destroy(p);
	}
	e->deinit();
	return 0;
}
