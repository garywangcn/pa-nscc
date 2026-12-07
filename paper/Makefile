# Build the paper with pdflatex + bibtex (arXiv-compatible toolchain).
TEX := pdflatex -interaction=nonstopmode -halt-on-error

.PHONY: all clean arxiv
all: main.pdf

main.pdf: main.tex macros.tex refs.bib $(wildcard sections/*.tex figs/*.tex tables/*.tex)
	$(TEX) main.tex >/dev/null
	bibtex main >/dev/null || true
	$(TEX) main.tex >/dev/null
	$(TEX) main.tex >/dev/null

arxiv: main.pdf
	bash scripts/pack_arxiv.sh

clean:
	rm -f *.aux *.bbl *.blg *.log *.out *.toc *.fls *.fdb_latexmk main.pdf build.out
	rm -rf arxiv-build arxiv-submission.tar.gz
