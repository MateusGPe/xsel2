import pytest
import scraperpy

CATALOG_HTML = """
<!DOCTYPE html>
<html>
<body>
  <main>
    <ul class="products">
      <li class="card"><h2 class="title">Alpha</h2><span class="price">$10.00</span></li>
      <li class="card"><h2 class="title">Beta</h2><span class="price">$20.00</span></li>
      <li class="card"><h2 class="title">Gamma</h2><span class="price">$30.00</span></li>
    </ul>
  </main>
</body>
</html>
"""


@pytest.mark.skipif(not scraperpy.HAS_EIDOS, reason="Built with XSEL_USE_EIDOS=OFF")
def test_eidos_fit_extract_distill_python():
    s = scraperpy.ScraperPy()
    s.eidos_fit(
        key="items",
        mode="list",
        normalize=True,
        context={"locale": "en-US"},
        save_model_key="rules",
        diag_key="diag",
        diag={"min_records": 1},
    )
    s.eidos_distill(key="distilled", format="html", top_k=2)

    out = s.from_string(CATALOG_HTML)
    assert len(out["items"]) == 3
    assert out["diag"]["healthy"] is True
    assert isinstance(out["rules"], dict)
    assert isinstance(out["distilled"], str) and len(out["distilled"]) > 0

    metrics = s.metrics()
    assert metrics["eidos_fit_attempts"] == 1
    assert metrics["eidos_distill_attempts"] == 1

    ext = scraperpy.ScraperPy()
    ext.eidos_extract(model=out["rules"], key="extracted")
    out2 = ext.from_string(CATALOG_HTML)
    assert len(out2["extracted"]) == 3
    assert ext.metrics()["eidos_extract_attempts"] == 1
