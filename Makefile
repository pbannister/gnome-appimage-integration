#
#	Makefile for the GNOME AppImage Integration project.
#
#	This Makefile is the human-facing driver.
#	Each rule calls the appropriate tool instead of reimplementing work:
#		rules:  sh scripts/rules-import.sh (unpack pinned shared rules into common.in/)
#		guidance: sh scripts/guidance-import.sh (unpack pinned writing guidance into guidance.in/)
#		build:  sh scripts/program-build.sh (readers and command-line tools)
#		        The build tree is written to dataflow.out/build/.
#		site:   sh scripts/site-state-fetch.sh (live state, owning host)
#		        sh scripts/site-build.sh + sh scripts/site-condense.sh
#		        then sh scripts/leak-gate.sh site.out (the project-side
#		        sanitization check; the homelab re-runs its own at publish)
#		        (the standard page set; see prompts/features/02-project-pages.md)
#		check:  sh scripts/leak-gate.sh site.out (the gate alone)
#		state:  sh scripts/site-state-fetch.sh (refresh the live-state file only)
#		clean:  remove generated output, including the path-bound build tree
#		test:   npm test (imports common.in/ if needed, then runs project + shared tests)
#		deploy: RETIRED - all publishing to labs.bannister.us goes through
#		        the homelab project (homelab-publish; see the homelab's
#		        documents/09-project-pages-conventions.md). This target
#		        only reminds you of that; use the homelab's make deploy.
#		install: sh scripts/program-install.sh (prefix defaults to $HOME/.local)
#		release: sh scripts/release-package.sh (the files a GitHub release publishes)
#		release-publish: sh scripts/release-publish.sh (needs the GitHub CLI)
#

rules:
	sh scripts/rules-import.sh

guidance:
	sh scripts/guidance-import.sh

build:
	sh scripts/program-build.sh

state:
	sh scripts/site-state-fetch.sh

site:
	sh scripts/site-state-fetch.sh
	sh scripts/site-build.sh
	sh scripts/site-condense.sh
	sh scripts/leak-gate.sh site.out

check:
	sh scripts/leak-gate.sh site.out

clean:
	rm -rf dataflow.out/build dataflow.out/release dataflow.out/generated
	rm -f dataflow.out/* site.out/* logs/* common.in/* common.in/.[!.]*
	touch common.in/.gitkeep
	rm -f guidance.in/* guidance.in/.[!.]*
	touch guidance.in/.gitkeep

test:
	npm test

deploy:
	@echo '==== RETIRED: publishing goes through the homelab project (homelab-publish).'
	@echo '==== Build the pages here (make site), then run the homelab''s "make deploy"'
	@echo '==== to publish (see homelab documents/09-project-pages-conventions.md).'

install: build
	sh scripts/program-install.sh

release:
	sh scripts/release-package.sh

release-publish:
	sh scripts/release-publish.sh

.PHONY: rules guidance build site state check clean test deploy install release release-publish
