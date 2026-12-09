#include <catch2/catch_test_macros.hpp>
#include "scraper/js/dom_mut.hpp"
#include <lxml2-query.h>

namespace dom_mut = scraper::js::dom_mut;

TEST_CASE("dom_mut: set_attribute and remove_attribute", "[dom_mut]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div id='app' data-old='1'>hello</div>"));
  auto root = doc.FindFirst("#app");
  REQUIRE(root.has_value());

  REQUIRE(dom_mut::set_attribute(root->getRaw(), "data-new", "42"));
  REQUIRE(root->Attribute("data-new") == "42");
  REQUIRE(doc.FindFirst("[data-new='42']").has_value());

  // Overwrite existing attribute
  REQUIRE(dom_mut::set_attribute(root->getRaw(), "data-old", "2"));
  REQUIRE(root->Attribute("data-old") == "2");

  // Remove attribute
  REQUIRE(dom_mut::remove_attribute(root->getRaw(), "data-old"));
  REQUIRE_FALSE(root->HasAttribute("data-old"));
  REQUIRE_FALSE(doc.FindFirst("[data-old]").has_value());
}

TEST_CASE("dom_mut: set_text_content replaces children with text",
          "[dom_mut]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div id='box'><span>old</span><b>text</b></div>"));
  auto box = doc.FindFirst("#box");
  REQUIRE(box.has_value());

  REQUIRE(dom_mut::set_text_content(doc.getNativeDoc(), box->getRaw(),
                                    "clean & <safe>"));
  REQUIRE(box->Text() == "clean & <safe>");
  REQUIRE_FALSE(doc.FindFirst("#box span").has_value());
}

TEST_CASE("dom_mut: set_inner_html parses fragment and replaces children",
          "[dom_mut]") {
  Document doc;
  REQUIRE(doc.parseMemory("<ul id='list'><li>old</li></ul>"));
  auto list = doc.FindFirst("#list");
  REQUIRE(list.has_value());

  REQUIRE(dom_mut::set_inner_html(doc.getNativeDoc(), list->getRaw(),
                                  "<li class='a'>One</li><li class='b'>Two</li>"));
  auto items = doc.Find("#list li");
  REQUIRE(items.size() == 2);
  REQUIRE(items[0]->Text() == "One");
  REQUIRE(items[0]->Attribute("class") == "a");
  REQUIRE(items[1]->Text() == "Two");
}

TEST_CASE("dom_mut: create_element, create_text_node, append_child, remove",
          "[dom_mut]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div id='root'><p id='bye'>gone</p></div>"));
  auto root = doc.FindFirst("#root");
  REQUIRE(root.has_value());

  lxq::NativeNodePtr span =
      dom_mut::create_element(doc.getNativeDoc(), "span");
  REQUIRE(span != nullptr);
  REQUIRE(dom_mut::set_attribute(span, "class", "badge"));

  lxq::NativeNodePtr txt =
      dom_mut::create_text_node(doc.getNativeDoc(), "New");
  REQUIRE(txt != nullptr);
  REQUIRE(dom_mut::append_child(span, txt));
  REQUIRE(dom_mut::append_child(root->getRaw(), span));

  auto found = doc.FindFirst("#root span.badge");
  REQUIRE(found.has_value());
  REQUIRE(found->Text() == "New");

  auto bye = doc.FindFirst("#bye");
  REQUIRE(bye.has_value());
  REQUIRE(dom_mut::remove_node(bye->getRaw()));
  REQUIRE_FALSE(doc.FindFirst("#bye").has_value());
}

TEST_CASE("dom_mut hardening: rejects ancestor cycles, self-append, and invalid parents",
          "[dom_mut][hardening]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body><div id='p'><span id='c'>hi</span></div></body></html>"));
  auto p = doc.FindFirst("#p");
  auto c = doc.FindFirst("#c");
  REQUIRE(p.has_value());
  REQUIRE(c.has_value());

  // Self-append and ancestor-cycle append must fail safely
  CHECK_FALSE(dom_mut::append_child(p->getRaw(), p->getRaw()));
  CHECK_FALSE(dom_mut::append_child(c->getRaw(), p->getRaw()));

  // Empty text node creation must succeed cleanly on both backends
  lxq::NativeNodePtr empty_txt = dom_mut::create_text_node(doc.getNativeDoc(), "");
  CHECK(empty_txt != nullptr);
  if (empty_txt != nullptr) {
    CHECK(dom_mut::append_child(c->getRaw(), empty_txt));
  }
}
