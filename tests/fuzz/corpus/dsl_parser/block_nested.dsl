Main := Scraper().select(".card", "items").(.find("h2", Value.Text).set("name").find(".price", Value.Text).set("price"));
