from typing import Annotated, Optional

from fastapi import FastAPI, Header, Query
from pydantic import BaseModel

from items import router

app = FastAPI()
app.include_router(router, prefix="/v1")


class Tag(BaseModel):
    name: str


class Item(BaseModel):
    title: str
    price: float = 0.0
    tags: list[Tag] = []
    available: bool = True


@app.get("/items/{item_id}")
async def read_item(item_id: int, q: Optional[str] = None, limit: int = Query(10)):
    return {}


@app.post("/items")
async def create_item(item: Item, x_token: Annotated[str, Header()]):
    return item
