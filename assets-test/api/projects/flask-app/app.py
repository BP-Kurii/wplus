from flask import Flask, request, render_template
from users import bp as users_bp

app = Flask(__name__)
app.register_blueprint(users_bp, url_prefix="/api")


@app.route("/")
def index():
    return render_template("index.html")


@app.route("/health")
def health():
    return {"ok": True}
