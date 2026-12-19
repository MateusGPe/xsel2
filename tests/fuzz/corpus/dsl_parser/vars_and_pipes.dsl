let sel = "a.link";
Main := Scraper().find(sel, Value.Attr("href")).set("url");
